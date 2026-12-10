/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test that the undo of a failed installation acts only in the directories the installation used
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A package installs a.txt (new) and b.txt (replacing an older b.txt) into a target directory, moves m.txt into it
 * (MoveFile table), and then a deferred EXE action fails, so the installation is rolled back.
 * - Plain failure: the rollback restores the old b.txt, deletes a.txt, moves m.txt back and leaves no backup copy.
 * - The failing action first moves the backup copies to another directory ("victim"), replaces the target directory
 *   with a junction to the victim directory and then fails: the rollback must not delete or replace anything in the
 *   victim directory (a user who can write the target directory must not be able to send the installer's file
 *   operations elsewhere).
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#define CONTENT_A L"new-a, the file the package creates"
#define CONTENT_B L"new-b, the file that replaces the older one"

static WCHAR g_base[MAX_PATH], g_pkgdir[MAX_PATH], g_target[MAX_PATH], g_victim[MAX_PATH], g_mvsrc[MAX_PATH];
static WCHAR g_stale[MAX_PATH], g_jdir[MAX_PATH], g_cmd[MAX_PATH];

static const WCHAR g_journal[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\RosPendingBackups";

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

static BOOL WriteText(LPCWSTR pszDir, LPCWSTR pszName, LPCWSTR pszText)
{
    WCHAR szPath[MAX_PATH];
    char buf[128];
    DWORD cb;
    HANDLE hFile;
    BOOL bOk;

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, pszName);
    cb = WideCharToMultiByte(CP_ACP, 0, pszText, -1, buf, sizeof(buf), NULL, NULL) - 1;
    hFile = CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    bOk = WriteFile(hFile, buf, cb, &cb, NULL);
    CloseHandle(hFile);
    return bOk;
}

/* the text of a file, or "" when there is none */
static void ReadText(LPCWSTR pszDir, LPCWSTR pszName, WCHAR *pszText, DWORD cchText)
{
    WCHAR szPath[MAX_PATH];
    char buf[128];
    DWORD cb = 0;
    HANDLE hFile;

    pszText[0] = UNICODE_NULL;
    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, pszName);
    hFile = CreateFileW(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(hFile, buf, sizeof(buf) - 1, &cb, NULL))
        cb = 0;
    CloseHandle(hFile);
    buf[cb] = 0;
    MultiByteToWideChar(CP_ACP, 0, buf, -1, pszText, cchText);
}

static int CountBackups(LPCWSTR pszDir)
{
    WCHAR szPattern[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;
    int n = 0;

    StringCchPrintfW(szPattern, ARRAYSIZE(szPattern), L"%s\\rbf*.tmp", pszDir);
    hFind = FindFirstFileW(szPattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return 0;
    do n++; while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return n;
}

static void EmptyDir(LPCWSTR pszDir)
{
    WCHAR szPattern[MAX_PATH], szPath[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;

    if (GetFileAttributesW(pszDir) & FILE_ATTRIBUTE_REPARSE_POINT)
        return; /* a junction: its target is emptied on its own */
    StringCchPrintfW(szPattern, ARRAYSIZE(szPattern), L"%s\\*", pszDir);
    hFind = FindFirstFileW(szPattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, fd.cFileName);
        SetFileAttributesW(szPath, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(szPath);
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

static void CleanUp(void)
{
    WCHAR szSrc[MAX_PATH], szPkg[MAX_PATH];

    EmptyDir(g_target);
    RemoveDirectoryW(g_target); /* the directory, or the junction itself */
    EmptyDir(g_victim);
    RemoveDirectoryW(g_victim);
    EmptyDir(g_mvsrc);
    RemoveDirectoryW(g_mvsrc);
    RemoveDirectoryW(g_jdir); /* a junction */
    EmptyDir(g_stale);
    RemoveDirectoryW(g_stale);
    StringCchPrintfW(szSrc, ARRAYSIZE(szSrc), L"%s\\src", g_pkgdir);
    EmptyDir(szSrc);
    RemoveDirectoryW(szSrc);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%s\\rb.msi", g_pkgdir);
    DeleteFileW(szPkg);
    RemoveDirectoryW(g_pkgdir);
    RemoveDirectoryW(g_base);
}

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszFailCmd)
{
    MSIHANDLE hDatabase, hSummary, hRecord;
    WCHAR szQuery[256];
    UINT r;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    bOk = RunQuery(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '{6B0E2C51-3F7A-4D29-8E14-A5C9D3B2F071}')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Rollback redirect test')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'TARGETDIR', 'src')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `Condition`, `KeyPath`) VALUES ('c1', '{0E5B7A31-9C42-4F18-B6D3-2A7E1C9F4B60}', 'INSTALLDIR', 0, '', 'fa')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Feature` (`Feature`, `Feature_Parent`, `Title`, `Description`, `Display`, `Level`, `Directory_`, `Attributes`) VALUES ('f1', '', 'f1', '', 1, 1, 'INSTALLDIR', 0)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('f1', 'c1')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` SHORT NOT NULL PRIMARY KEY `File`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`, `DiskPrompt`, `Cabinet`, `VolumeLabel`, `Source`) VALUES (1, 2, '', '', 'DISK1', '')", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `MoveFile` (`FileKey` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `SourceName` CHAR(255), `DestName` CHAR(255), `SourceFolder` CHAR(72), `DestFolder` CHAR(72) NOT NULL, `Options` SHORT NOT NULL PRIMARY KEY `FileKey`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `MoveFile` (`FileKey`, `Component_`, `SourceName`, `DestName`, `SourceFolder`, `DestFolder`, `Options`) VALUES ('mv', 'c1', 'm.txt', 'm.txt', 'MVSRC', 'INSTALLDIR', 1)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `CustomAction` (`Action` CHAR(72) NOT NULL, `Type` SHORT NOT NULL, `Source` CHAR(72), `Target` CHAR(0), `ExtendedType` LONG PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostInitialize', 800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('FileCost', 900)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('CostFinalize', 1000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallValidate', 1400)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallInitialize', 1500)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('ProcessComponents', 1600)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('MoveFiles', 3800)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFiles', 4000)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('Fail', 4100)", 0) &&
          RunQuery(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('InstallFinalize', 6600)", 0);
    if (bOk)
    {
        StringCchPrintfW(szQuery, ARRAYSIZE(szQuery),
                         L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Version`, `Language`, `Attributes`, `Sequence`) VALUES ('fa', 'c1', 'a.txt', %d, '', '', 0, 1)",
                         lstrlenW(CONTENT_A));
        bOk = RunQuery(hDatabase, szQuery, 0);
        StringCchPrintfW(szQuery, ARRAYSIZE(szQuery),
                         L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Version`, `Language`, `Attributes`, `Sequence`) VALUES ('fb', 'c1', 'b.txt', %d, '', '', 0, 2)",
                         lstrlenW(CONTENT_B));
        bOk = bOk && RunQuery(hDatabase, szQuery, 0);
    }
    if (bOk)
    {
        /* deferred (0x400) EXE with a working directory (34); a non-zero exit fails the installation */
        hRecord = MsiCreateRecord(1);
        MsiRecordSetStringW(hRecord, 1, pszFailCmd);
        bOk = RunQuery(hDatabase, L"INSERT INTO `CustomAction` (`Action`, `Type`, `Source`, `Target`) VALUES ('Fail', 1058, 'TARGETDIR', ?)", hRecord);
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
        MsiSummaryInfoSetPropertyW(hSummary, PID_TEMPLATE, VT_LPSTR, 0, NULL, L"Intel;1033");
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, L"{4C8D1E27-5B6A-4F03-9A2E-7D1B3C5E8F94}");
        MsiSummaryInfoSetPropertyW(hSummary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL);
        /* uncompressed source files with long names, under the package's directory */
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

static BOOL Prepare(void)
{
    WCHAR szSrc[MAX_PATH];

    CleanUp();
    StringCchPrintfW(szSrc, ARRAYSIZE(szSrc), L"%s\\src", g_pkgdir);
    return CreateDirectoryW(g_base, NULL) && CreateDirectoryW(g_pkgdir, NULL) && CreateDirectoryW(szSrc, NULL) &&
           CreateDirectoryW(g_target, NULL) && CreateDirectoryW(g_victim, NULL) && CreateDirectoryW(g_mvsrc, NULL) &&
           WriteText(szSrc, L"a.txt", CONTENT_A) && WriteText(szSrc, L"b.txt", CONTENT_B) &&
           WriteText(g_target, L"b.txt", L"old") && WriteText(g_mvsrc, L"m.txt", L"move-me") &&
           WriteText(g_victim, L"a.txt", L"precious-a") && WriteText(g_victim, L"b.txt", L"precious-b");
}

static UINT Install(LPCWSTR pszFailCmd)
{
    WCHAR szPkg[MAX_PATH], szCmdLine[3 * MAX_PATH];

    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%s\\rb.msi", g_pkgdir);
    if (!CreatePackage(szPkg, pszFailCmd))
        return (UINT)-1;
    StringCchPrintfW(szCmdLine, ARRAYSIZE(szCmdLine), L"INSTALLDIR=\"%s\\\" MVSRC=\"%s\\\"", g_target, g_mvsrc);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
    return MsiInstallProductW(szPkg, szCmdLine);
}

/* cmd.exe /c <command>, waited for */
static BOOL RunCmd(LPCWSTR pszCommand)
{
    WCHAR szLine[4 * MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    StringCchPrintfW(szLine, ARRAYSIZE(szLine), L"\"%s\" /c %s", g_cmd, pszCommand);
    if (!CreateProcessW(NULL, szLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return FALSE;
    WaitForSingleObject(pi.hProcess, 30000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

static BOOL IsReadOnly(LPCWSTR pszDir, LPCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];
    DWORD dwAttrs;

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, pszName);
    dwAttrs = GetFileAttributesW(szPath);
    return dwAttrs != INVALID_FILE_ATTRIBUTES && (dwAttrs & FILE_ATTRIBUTE_READONLY);
}

static BOOL MakeReadOnly(LPCWSTR pszDir, LPCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, pszName);
    return SetFileAttributesW(szPath, FILE_ATTRIBUTE_READONLY);
}

static BOOL IsReparsePoint(LPCWSTR pszDir, LPCWSTR pszName)
{
    WCHAR szPath[MAX_PATH];
    DWORD dwAttrs;

    StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", pszDir, pszName);
    dwAttrs = GetFileAttributesW(szPath);
    return dwAttrs != INVALID_FILE_ATTRIBUTES && (dwAttrs & FILE_ATTRIBUTE_REPARSE_POINT);
}

/* Whether this system can make a file symbolic link (the rows that need one are skipped otherwise) */
static BOOL CanMakeFileSymlink(void)
{
    typedef BOOLEAN (WINAPI *PFN_CREATESYMLINK)(LPCWSTR, LPCWSTR, DWORD);
    PFN_CREATESYMLINK pCreate = (PFN_CREATESYMLINK)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                  "CreateSymbolicLinkW");
    WCHAR szLink[MAX_PATH], szTarget[MAX_PATH];
    BOOL bOk;

    if (!pCreate)
        return FALSE;
    StringCchPrintfW(szLink, ARRAYSIZE(szLink), L"%s\\probe.lnk", g_base);
    StringCchPrintfW(szTarget, ARRAYSIZE(szTarget), L"%s\\a.txt", g_victim);
    bOk = pCreate(szLink, szTarget, 0) && IsReparsePoint(g_base, L"probe.lnk");
    DeleteFileW(szLink);
    return bOk;
}

/* netapi32 is not linked: NetUserAdd / NetUserDel by name (USER_INFO_1, level 1) */
typedef struct
{
    LPWSTR usri1_name, usri1_password;
    DWORD usri1_password_age, usri1_priv;
    LPWSTR usri1_home_dir, usri1_comment;
    DWORD usri1_flags;
    LPWSTR usri1_script_path;
} TEST_USER_INFO_1;
typedef DWORD (WINAPI *PFN_NETUSERADD)(LPCWSTR, DWORD, LPBYTE, LPDWORD);
typedef DWORD (WINAPI *PFN_NETUSERDEL)(LPCWSTR, LPCWSTR);

/* A standard user may not write the journal of backups (the clean-up of the next installation trusts its names) */
static void TestJournalAccess(void)
{
    static const WCHAR szPassword[] = L"Rb#Journal1pw";
    HMODULE hNetapi = LoadLibraryW(L"netapi32.dll");
    PFN_NETUSERADD pNetUserAdd = hNetapi ? (PFN_NETUSERADD)GetProcAddress(hNetapi, "NetUserAdd") : NULL;
    PFN_NETUSERDEL pNetUserDel = hNetapi ? (PFN_NETUSERDEL)GetProcAddress(hNetapi, "NetUserDel") : NULL;
    TEST_USER_INFO_1 ui;
    WCHAR szUser[32];
    HANDLE hToken;
    HKEY hKey;
    DWORD dwErr;
    LONG lr;

    if (!pNetUserAdd || !pNetUserDel)
    {
        skip("journal access: no NetUserAdd\n");
        return;
    }
    /* the key exists (an installation made it) */
    lr = RegCreateKeyExW(HKEY_LOCAL_MACHINE, g_journal, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &hKey, NULL);
    ok(lr == ERROR_SUCCESS, "journal access: RegCreateKeyExW %ld\n", lr);
    if (lr == ERROR_SUCCESS)
        RegCloseKey(hKey);

    StringCchPrintfW(szUser, ARRAYSIZE(szUser), L"rbjrnl%lu", GetCurrentProcessId() % 100000);
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = szUser;
    ui.usri1_password = (LPWSTR)szPassword;
    ui.usri1_priv = 1; /* USER_PRIV_USER */
    ui.usri1_flags = 0x0001 | 0x10000; /* UF_SCRIPT | UF_DONT_EXPIRE_PASSWD */
    dwErr = pNetUserAdd(NULL, 1, (LPBYTE)&ui, NULL);
    ok(dwErr == 0, "journal access: NetUserAdd %lu\n", dwErr);
    if (dwErr)
        return;
    if (LogonUserW(szUser, (LPWSTR)L".", (LPWSTR)szPassword, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
    {
        if (ImpersonateLoggedOnUser(hToken))
        {
            lr = RegOpenKeyExW(HKEY_LOCAL_MACHINE, g_journal, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &hKey);
            ok(lr == ERROR_ACCESS_DENIED, "journal access: a standard user opens the journal to write: %ld\n", lr);
            if (lr == ERROR_SUCCESS)
                RegCloseKey(hKey);
            lr = RegCreateKeyExW(HKEY_LOCAL_MACHINE, g_journal, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL,
                                 &hKey, NULL);
            ok(lr == ERROR_ACCESS_DENIED, "journal access: a standard user creates or opens the journal to write: %ld\n", lr);
            if (lr == ERROR_SUCCESS)
                RegCloseKey(hKey);
            RevertToSelf();
        }
        else
            ok(0, "journal access: ImpersonateLoggedOnUser %lu\n", GetLastError());
        CloseHandle(hToken);
    }
    else
        ok(0, "journal access: LogonUserW %lu\n", GetLastError());
    pNetUserDel(NULL, szUser);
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

START_TEST(RollbackRedirect)
{
    WCHAR szCmd[MAX_PATH], szFail[6 * MAX_PATH], szText[128];
    UINT r;

    if (!IsElevatedAdministrator())
    {
        skip("not an elevated administrator\n");
        return;
    }
    GetSystemDirectoryW(szCmd, ARRAYSIZE(szCmd));
    StringCchCatW(szCmd, ARRAYSIZE(szCmd), L"\\cmd.exe");
    GetTempPathW(ARRAYSIZE(g_base), g_base);
    StringCchCatW(g_base, ARRAYSIZE(g_base), L"msirbredir");
    StringCchPrintfW(g_pkgdir, ARRAYSIZE(g_pkgdir), L"%s\\pkg", g_base);
    StringCchPrintfW(g_target, ARRAYSIZE(g_target), L"%s\\target", g_base);
    StringCchPrintfW(g_victim, ARRAYSIZE(g_victim), L"%s\\victim", g_base);
    StringCchPrintfW(g_mvsrc, ARRAYSIZE(g_mvsrc), L"%s\\mvsrc", g_base);
    StringCchPrintfW(g_stale, ARRAYSIZE(g_stale), L"%s\\stale", g_base);
    StringCchPrintfW(g_jdir, ARRAYSIZE(g_jdir), L"%s\\jdir", g_base);
    StringCchCopyW(g_cmd, ARRAYSIZE(g_cmd), szCmd);

    /* the plain rollback */
    if (!Prepare())
    {
        skip("cannot prepare the directories (%lu)\n", GetLastError());
        CleanUp();
        return;
    }
    StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
    r = Install(szFail);
    ok(r == ERROR_INSTALL_FAILURE, "plain: MsiInstallProductW returned %u\n", r);
    ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
    ok(!wcscmp(szText, L"old"), "plain: b.txt is '%S' after the rollback, expected the old one\n", szText);
    ok(GetFileAttributesW(g_target) != INVALID_FILE_ATTRIBUTES, "plain: the target directory is gone\n");
    ReadText(g_target, L"a.txt", szText, ARRAYSIZE(szText));
    ok(!szText[0], "plain: a.txt is still there after the rollback ('%S')\n", szText);
    ok(CountBackups(g_target) == 0, "plain: %d backup copies left\n", CountBackups(g_target));
    ReadText(g_mvsrc, L"m.txt", szText, ARRAYSIZE(szText));
    ok(!wcscmp(szText, L"move-me"), "plain: m.txt was not moved back ('%S')\n", szText);
    ReadText(g_target, L"m.txt", szText, ARRAYSIZE(szText));
    ok(!szText[0], "plain: m.txt is still in the target directory\n");

    /* the target directory becomes a junction to another directory before the rollback */
    CleanUp();
    if (!Prepare())
    {
        skip("cannot prepare the directories (%lu)\n", GetLastError());
        CleanUp();
        return;
    }
    StringCchPrintfW(szFail, ARRAYSIZE(szFail),
                     L"\"%s\" /c move /y \"%s\\rbf*.tmp\" \"%s\" & rmdir /s /q \"%s\" & mklink /j \"%s\" \"%s\" & exit 1",
                     szCmd, g_target, g_victim, g_target, g_target, g_victim);
    r = Install(szFail);
    ok(r == ERROR_INSTALL_FAILURE, "junction: MsiInstallProductW returned %u\n", r);
    ok((GetFileAttributesW(g_target) & FILE_ATTRIBUTE_REPARSE_POINT) && GetFileAttributesW(g_target) != INVALID_FILE_ATTRIBUTES,
       "junction: the action did not make the junction (0x%lx)\n", GetFileAttributesW(g_target));
    ReadText(g_victim, L"a.txt", szText, ARRAYSIZE(szText));
    ok(!wcscmp(szText, L"precious-a"), "junction: the rollback deleted or changed a.txt of the other directory ('%S')\n", szText);
    ReadText(g_victim, L"b.txt", szText, ARRAYSIZE(szText));
    ok(!wcscmp(szText, L"precious-b"), "junction: the rollback replaced b.txt of the other directory ('%S')\n", szText);

    /* the file the install created becomes a hard link to a read-only file elsewhere: the undo neither changes that
       file's attributes nor removes the link (a file with another name is not the install's own) */
    CleanUp();
    if (Prepare() && WriteText(g_victim, L"h.txt", L"precious-h") && MakeReadOnly(g_victim, L"h.txt"))
    {
        StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c del \"%s\\a.txt\" & mklink /h \"%s\\a.txt\" \"%s\\h.txt\" & exit 1",
                         szCmd, g_target, g_target, g_victim);
        r = Install(szFail);
        ok(r == ERROR_INSTALL_FAILURE, "hard link: MsiInstallProductW returned %u\n", r);
        ReadText(g_victim, L"h.txt", szText, ARRAYSIZE(szText));
        ok(!wcscmp(szText, L"precious-h"), "hard link: h.txt of the other directory is '%S'\n", szText);
        ok(IsReadOnly(g_victim, L"h.txt"), "hard link: the rollback changed the attributes of h.txt of the other directory\n");
        ReadText(g_target, L"a.txt", szText, ARRAYSIZE(szText));
        ok(!wcscmp(szText, L"precious-h"), "hard link: the link a.txt was not left alone ('%S')\n", szText);
    }
    else
        skip("hard link: cannot prepare the directories (%lu)\n", GetLastError());

    /* the file the install created becomes a symbolic link to a read-only file elsewhere: the undo does not follow it */
    CleanUp();
    if (!Prepare() || !WriteText(g_victim, L"s.txt", L"precious-s") || !MakeReadOnly(g_victim, L"s.txt"))
        skip("symbolic link: cannot prepare the directories (%lu)\n", GetLastError());
    else if (!CanMakeFileSymlink())
        skip("symbolic link: no file symbolic links here\n");
    else
    {
        StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c del \"%s\\a.txt\" & mklink \"%s\\a.txt\" \"%s\\s.txt\" & exit 1",
                         szCmd, g_target, g_target, g_victim);
        r = Install(szFail);
        ok(r == ERROR_INSTALL_FAILURE, "symbolic link: MsiInstallProductW returned %u\n", r);
        ReadText(g_victim, L"s.txt", szText, ARRAYSIZE(szText));
        ok(!wcscmp(szText, L"precious-s"), "symbolic link: s.txt of the other directory is '%S'\n", szText);
        ok(IsReadOnly(g_victim, L"s.txt"), "symbolic link: the rollback changed the attributes of s.txt of the other directory\n");
        ok(IsReparsePoint(g_target, L"a.txt"), "symbolic link: the link a.txt was not left alone\n");
    }

    /* the journal of backups left by a crashed install names a backup through a junction (a forged entry) and a real
       one: the next install deletes the real one and nothing behind the junction */
    CleanUp();
    if (Prepare() && CreateDirectoryW(g_stale, NULL) && WriteText(g_stale, L"rbf5678.tmp", L"stale") &&
        WriteText(g_victim, L"rbf1234.tmp", L"precious-r"))
    {
        WCHAR szLine[3 * MAX_PATH], szName[MAX_PATH];
        HKEY hKey;
        LONG lr;

        StringCchPrintfW(szLine, ARRAYSIZE(szLine), L"mklink /j \"%s\" \"%s\"", g_jdir, g_victim);
        RunCmd(szLine);
        ok(IsReparsePoint(g_base, L"jdir"), "journal: the junction was not made\n");
        lr = RegCreateKeyExW(HKEY_LOCAL_MACHINE, g_journal, 0, NULL, 0, KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
                             NULL, &hKey, NULL);
        ok(lr == ERROR_SUCCESS, "journal: RegCreateKeyExW %ld\n", lr);
        if (lr == ERROR_SUCCESS)
        {
            /* a process id of 0 is never running */
            StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s\\rbf1234.tmp", g_jdir);
            RegSetValueExW(hKey, szName, 0, REG_SZ, (const BYTE *)L"0|x", 4 * sizeof(WCHAR));
            StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s\\rbf5678.tmp", g_stale);
            RegSetValueExW(hKey, szName, 0, REG_SZ, (const BYTE *)L"0|y", 4 * sizeof(WCHAR));
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "journal: MsiInstallProductW returned %u\n", r);
            ReadText(g_victim, L"rbf1234.tmp", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"precious-r"), "journal: the clean-up deleted a file behind a junction ('%S')\n", szText);
            ReadText(g_stale, L"rbf5678.tmp", szText, ARRAYSIZE(szText));
            ok(!szText[0], "journal: the stale backup was not deleted ('%S')\n", szText);
            StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s\\rbf1234.tmp", g_jdir);
            ok(RegQueryValueExW(hKey, szName, NULL, NULL, NULL, NULL) == ERROR_FILE_NOT_FOUND,
               "journal: the forged entry is still there\n");
            RegDeleteValueW(hKey, szName);
            StringCchPrintfW(szName, ARRAYSIZE(szName), L"%s\\rbf5678.tmp", g_stale);
            RegDeleteValueW(hKey, szName);
            RegCloseKey(hKey);
        }
    }
    else
        skip("journal: cannot prepare the directories (%lu)\n", GetLastError());

    CleanUp();
    TestJournalAccess();
}
