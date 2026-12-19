/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A side-by-side assembly a package installs is in place for the deferred custom actions after InstallFiles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The package installs a Win32 assembly of its own (MsiAssembly, MsiAssemblyName: one file and its manifest) and has a
 * deferred DLL action, sequenced after InstallFiles and MsiPublishAssemblies, that builds an activation context from a
 * manifest depending on that assembly (msi_cadir.dll CheckSxsDependency). The action fails, and with it the
 * installation, when the assembly is not in the side-by-side store yet. This is the order a program needs that the
 * same package installs together with its runtime and starts from a deferred action (Office 2010's msohtmed.exe and
 * Microsoft.VC90.CRT). The assembly's name contains the test's process id, so an assembly left by an earlier run
 * cannot satisfy the dependency. Needs an elevated administrator and the Installer service; not run on the Windows
 * reference (it would install a product there).
 */

#include <apitest.h>

#include <winnls.h>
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

/* The product and component codes are made from the process id and the tick count: a run that crashed and left its
   product installed cannot make the next one fail with "another version is installed" */
static WCHAR g_szProduct[40], g_szComponent[40];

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

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszDir, LPCWSTR pszDll, LPCWSTR pszAssembly, LPCWSTR pszDepManifest)
{
    WCHAR szFile[MAX_PATH];
    MSIHANDLE hDatabase, hSummary;
    DWORD cbDll, cbManifest;
    UINT r;
    BOOL bOk;

    StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\os2asm.dll", pszDir);
    cbDll = FileSize(szFile);
    StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\os2asm.manifest", pszDir);
    cbManifest = FileSize(szFile);

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '%s')", g_szProduct) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Side-by-side before deferred test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ALLUSERS', '1')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('ProgramFilesFolder', 'TARGETDIR', '.')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'ProgramFilesFolder', 'os2sxs:.')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('AsmComp', '%s', 'INSTALLDIR', %s, 'os2asm.dll')", g_szComponent, TEST_COMPONENT_ATTRIBUTES) &&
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
          /* Attributes 1: a Win32 assembly, installed to the side-by-side store (no File_Application: global) */
          RunQuery(hDatabase, L"INSERT INTO `MsiAssembly` (`Component_`, `Feature_`, `File_Manifest`, `Attributes`) VALUES ('AsmComp', 'Main', 'os2asm.manifest', 1)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `MsiAssemblyName` (`Component_` CHAR(72) NOT NULL, `Name` CHAR(255) NOT NULL, `Value` CHAR(255) NOT NULL PRIMARY KEY `Component_`, `Name`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'name', '%s')", pszAssembly) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'version', '1.0.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'type', 'win32')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'processorArchitecture', '" TEST_ARCH L"')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MsiAssemblyName` (`Component_`, `Name`, `Value`) VALUES ('AsmComp', 'publicKeyToken', '" TEST_TOKEN L"')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Binary` (`Name` CHAR(72) NOT NULL, `Data` OBJECT NOT NULL PRIMARY KEY `Name`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(255), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQueryF(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('SetCheck', 51, 'CheckSxs', '%s')", pszDepManifest) &&
          /* deferred (0x400) + DLL in the Binary table (1) */
          RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('CheckSxs', 1025, 'cadir', 'CheckSxsDependency')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 900)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 1000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('SetCheck', 1100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 1400)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('ProcessComponents', 1600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('MsiUnpublishAssemblies', 1750)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RemoveFiles', 3500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFiles', 4000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('RegisterProduct', 6100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishFeatures', 6300)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('MsiPublishAssemblies', 6250)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('PublishProduct', 6400)", 0) &&
          /* after InstallFiles and MsiPublishAssemblies, before InstallFinalize: where Office has its self-registration */
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Condition`, `Sequence`) VALUES ('CheckSxs', 'NOT REMOVE', 6500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)", 0) &&
          AddStream(hDatabase, L"cadir", pszDll);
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
        /* long names, uncompressed source next to the package */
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
            bOk = Elevation.TokenIsElevated != 0;
        CloseHandle(hToken);
    }
    return bOk;
}

START_TEST(SxsBeforeDeferred)
{
    WCHAR szExe[MAX_PATH], szDll[MAX_PATH], szDir[MAX_PATH], szPath[MAX_PATH], szPackage[MAX_PATH];
    WCHAR szDep[MAX_PATH], szResult[MAX_PATH + 8], szAssembly[64];
    char szText[1024], szResultText[32] = "";
    LPWSTR pszSlash;
    HANDLE hFile;
    DWORD cbRead = 0;
    UINT r;

    if (!IsElevatedAdministrator())
    {
        skip("needs an elevated administrator\n");
        return;
    }

    GetModuleFileNameW(NULL, szExe, ARRAYSIZE(szExe));
    pszSlash = wcsrchr(szExe, L'\\');
    if (pszSlash) pszSlash[1] = UNICODE_NULL;
    StringCchPrintfW(szDll, ARRAYSIZE(szDll), L"%smsi_cadir.dll", szExe);
    if (GetFileAttributesW(szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%S is missing\n", szDll);
        return;
    }

    GetTempPathW(ARRAYSIZE(szDir), szDir);
    StringCchCatW(szDir, ARRAYSIZE(szDir), L"msi_sxsdeferred");
    CreateDirectoryW(szDir, NULL);
    StringCchPrintfW(szAssembly, ARRAYSIZE(szAssembly), L"Os2.SxsDeferred.Test%lu", GetCurrentProcessId());
    StringCchPrintfW(g_szProduct, ARRAYSIZE(g_szProduct), L"{6F0C2B7E-%04lX-4E91-8B4C-%012lX}",
                     GetCurrentProcessId() & 0xFFFF, GetTickCount());
    StringCchPrintfW(g_szComponent, ARRAYSIZE(g_szComponent), L"{9B2E4C71-%04lX-4F08-B5E2-%012lX}",
                     GetCurrentProcessId() & 0xFFFF, GetTickCount());

    /* the assembly: a manifest and one file (any file: nothing loads it) */
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.dll", szDir);
    ok(CopyFileW(szDll, szPath, FALSE), "CopyFileW failed: %lu\n", GetLastError());
    StringCchPrintfA(szText, ARRAYSIZE(szText),
                     "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                     "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
                     "  <assemblyIdentity type=\"win32\" name=\"%S\" version=\"1.0.0.0\" processorArchitecture=\"%S\" publicKeyToken=\"%S\"/>\r\n"
                     "  <file name=\"os2asm.dll\"/>\r\n"
                     "</assembly>\r\n", szAssembly, TEST_ARCH, TEST_TOKEN);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.manifest", szDir);
    WriteTextFile(szPath, szText);

    /* the manifest of a program that depends on it (not part of the package) */
    StringCchPrintfA(szText, ARRAYSIZE(szText),
                     "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
                     "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
                     "  <assemblyIdentity type=\"win32\" name=\"Os2.SxsDeferred.Client\" version=\"1.0.0.0\" processorArchitecture=\"%S\"/>\r\n"
                     "  <dependency><dependentAssembly>\r\n"
                     "    <assemblyIdentity type=\"win32\" name=\"%S\" version=\"1.0.0.0\" processorArchitecture=\"%S\" publicKeyToken=\"%S\"/>\r\n"
                     "  </dependentAssembly></dependency>\r\n"
                     "</assembly>\r\n", TEST_ARCH, szAssembly, TEST_ARCH, TEST_TOKEN);
    StringCchPrintfW(szDep, ARRAYSIZE(szDep), L"%s\\client.manifest", szDir);
    WriteTextFile(szDep, szText);
    StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s.result", szDep);
    DeleteFileW(szResult);

    StringCchPrintfW(szPackage, ARRAYSIZE(szPackage), L"%s\\sxsdeferred.msi", szDir);
    if (!CreatePackage(szPackage, szDir, szDll, szAssembly, szDep))
        return;

    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    r = MsiInstallProductW(szPackage, L"");
    ok(r == ERROR_SUCCESS, "MsiInstallProductW failed: %u\n", r);

    hFile = CreateFileW(szResult, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "the deferred action left no result: %lu\n", GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
    {
        ReadFile(hFile, szResultText, sizeof(szResultText) - 1, &cbRead, NULL);
        szResultText[cbRead] = 0;
        CloseHandle(hFile);
    }
    ok(!strcmp(szResultText, "ok"), "activation context in the deferred action: %s, expected ok\n", szResultText);

    if (r == ERROR_SUCCESS)
    {
        r = MsiInstallProductW(szPackage, L"REMOVE=ALL");
        ok(r == ERROR_SUCCESS, "removal failed: %u\n", r);
    }

    DeleteFileW(szResult);
    DeleteFileW(szDep);
    DeleteFileW(szPackage);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.dll", szDir);
    DeleteFileW(szPath);
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\os2asm.manifest", szDir);
    DeleteFileW(szPath);
    RemoveDirectoryW(szDir);
}
