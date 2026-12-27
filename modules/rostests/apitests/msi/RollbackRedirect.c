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
 * - The failing action replaces the target directory with a junction to another directory ("victim") and then fails:
 *   the rollback must not delete or replace anything in the victim directory (a user who can write the target
 *   directory must not be able to send the installer's file operations elsewhere).
 * - The backups are kept in a folder at the root of the system drive (Config.Msi) that only SYSTEM and the
 *   Administrators own and can open: a probe program that the failing action runs reads its owner and access list and
 *   what a standard user can do in it. A folder of that name that a standard user made (or a junction) is not used, nor
 *   changed. The backups of an installation that was stopped are deleted by the next one.
 */

#include <apitest.h>

#include <winnls.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>
#include <aclapi.h>
#include <sddl.h>
#include <testprofile.h>

#define CONTENT_A L"new-a, the file the package creates"
#define CONTENT_B L"new-b, the file that replaces the older one"

static WCHAR g_base[MAX_PATH], g_pkgdir[MAX_PATH], g_target[MAX_PATH], g_victim[MAX_PATH], g_mvsrc[MAX_PATH];
static WCHAR g_cmd[MAX_PATH];

static const WCHAR g_password[] = L"Rb#Journal1pw";
static WCHAR g_cfg[MAX_PATH], g_exe[MAX_PATH];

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
    StringCchPrintfW(szSrc, ARRAYSIZE(szSrc), L"%s\\src", g_pkgdir);
    EmptyDir(szSrc);
    RemoveDirectoryW(szSrc);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%s\\rb.msi", g_pkgdir);
    DeleteFileW(szPkg);
    RemoveDirectoryW(g_pkgdir);
    StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%s\\probe.txt", g_base);
    DeleteFileW(szPkg);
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

static BOOL AddTestUser(LPCWSTR pszUser)
{
    HMODULE hNetapi = LoadLibraryW(L"netapi32.dll");
    PFN_NETUSERADD pNetUserAdd = hNetapi ? (PFN_NETUSERADD)GetProcAddress(hNetapi, "NetUserAdd") : NULL;
    TEST_USER_INFO_1 ui;
    DWORD dwErr;

    if (!pNetUserAdd)
        return FALSE;
    memset(&ui, 0, sizeof(ui));
    ui.usri1_name = (LPWSTR)pszUser;
    ui.usri1_password = (LPWSTR)g_password;
    ui.usri1_priv = 1; /* USER_PRIV_USER */
    ui.usri1_flags = 0x0001 | 0x10000; /* UF_SCRIPT | UF_DONT_EXPIRE_PASSWD */
    dwErr = pNetUserAdd(NULL, 1, (LPBYTE)&ui, NULL);
    ok(dwErr == 0, "NetUserAdd %lu\n", dwErr);
    return dwErr == 0;
}

static void DelTestUser(LPCWSTR pszUser)
{
    HMODULE hNetapi = LoadLibraryW(L"netapi32.dll");
    PFN_NETUSERDEL pNetUserDel = hNetapi ? (PFN_NETUSERDEL)GetProcAddress(hNetapi, "NetUserDel") : NULL;

    /* A package run as the user leaves its profile */
    if (!DeleteTestProfile(pszUser))
        trace("the profile of %S is left\n", pszUser);
    if (pNetUserDel)
        pNetUserDel(NULL, pszUser);
}

/* Becomes the user (standard user) for the calls that follow; RevertToSelf ends it */
static BOOL BecomeUser(LPCWSTR pszUser, HANDLE *phToken)
{
    if (!LogonUserW((LPWSTR)pszUser, (LPWSTR)L".", (LPWSTR)g_password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, phToken))
        return FALSE;
    if (!ImpersonateLoggedOnUser(*phToken))
    {
        CloseHandle(*phToken);
        return FALSE;
    }
    return TRUE;
}

/* The text of a file, up to 4000 characters, "" when there is none */
static void ReadLarge(LPCWSTR pszPath, WCHAR *pszText, DWORD cchText)
{
    char buf[4001];
    DWORD cb = 0;
    HANDLE hFile;

    pszText[0] = UNICODE_NULL;
    hFile = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(hFile, buf, sizeof(buf) - 1, &cb, NULL))
        cb = 0;
    CloseHandle(hFile);
    buf[cb] = 0;
    MultiByteToWideChar(CP_ACP, 0, buf, -1, pszText, cchText);
}

static void ForgetFolder(LPCWSTR pszDir)
{
    EmptyDir(pszDir);
    RemoveDirectoryW(pszDir); /* the folder, or a junction */
}

/* The words of a command line, in place ("a b" is one word); returns how many */
static int SplitCommandLine(WCHAR *psz, WCHAR **argv, int cMax)
{
    int n = 0;

    while (*psz && n < cMax)
    {
        while (*psz == L' ')
            psz++;
        if (!*psz)
            break;
        if (*psz == L'"')
        {
            argv[n++] = ++psz;
            while (*psz && *psz != L'"')
                psz++;
        }
        else
        {
            argv[n++] = psz;
            while (*psz && *psz != L' ')
                psz++;
        }
        if (*psz)
            *psz++ = 0;
    }
    return n;
}

/* The probe: run by the failing action while the backups exist (named in the package's custom action, then exits with
   1, so the installation is rolled back). argv: test name, result file, standard user's name. What it finds is in the
   result file, one "key=value" per line. */
START_TEST(RollbackBackupProbe)
{
    WCHAR *argv[8];
    WCHAR szOut[MAX_PATH], szUser[64], szCfg[MAX_PATH], szPat[MAX_PATH], szFile[MAX_PATH], szSd[512] = L"";
    WCHAR szLine[1024];
    WIN32_FIND_DATAW fd;
    HANDLE hOut, hFind, hToken;
    PSECURITY_DESCRIPTOR pSd = NULL;
    LPWSTR pszSd = NULL;
    DWORD cb, dwAttr, dwErr;
    WCHAR szCmdLine[3 * MAX_PATH];
    int argc;

    StringCchCopyW(szCmdLine, ARRAYSIZE(szCmdLine), GetCommandLineW());
    argc = SplitCommandLine(szCmdLine, argv, ARRAYSIZE(argv));
    if (argc < 3)
        ExitProcess(1);
    StringCchCopyW(szOut, ARRAYSIZE(szOut), argv[2]);
    szUser[0] = 0;
    if (argc > 3)
        StringCchCopyW(szUser, ARRAYSIZE(szUser), argv[3]);
    hOut = CreateFileW(szOut, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hOut == INVALID_HANDLE_VALUE)
        ExitProcess(1);
#define PUT(...) do { char _b[1200]; int _n; StringCchPrintfW(szLine, ARRAYSIZE(szLine), __VA_ARGS__); \
    _n = WideCharToMultiByte(CP_ACP, 0, szLine, -1, _b, sizeof(_b), NULL, NULL) - 1; \
    if (_n > 0) WriteFile(hOut, _b, _n, &cb, NULL); } while (0)

    GetSystemWindowsDirectoryW(szCfg, ARRAYSIZE(szCfg));
    szCfg[3] = 0;
    StringCchCatW(szCfg, ARRAYSIZE(szCfg), L"Config.Msi");
    dwAttr = GetFileAttributesW(szCfg);
    PUT(L"folder=%s\n", dwAttr == INVALID_FILE_ATTRIBUTES ? L"none" : (dwAttr & FILE_ATTRIBUTE_REPARSE_POINT) ? L"reparse" :
        (dwAttr & FILE_ATTRIBUTE_DIRECTORY) ? L"directory" : L"file");
    if (GetNamedSecurityInfoW(szCfg, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL, &pSd) == ERROR_SUCCESS)
    {
        if (ConvertSecurityDescriptorToStringSecurityDescriptorW(pSd, SDDL_REVISION_1,
                                                                 OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                                                 &pszSd, NULL))
        {
            StringCchCopyW(szSd, ARRAYSIZE(szSd), pszSd);
            LocalFree(pszSd);
        }
        LocalFree(pSd);
    }
    PUT(L"security=%s\n", szSd);

    StringCchPrintfW(szPat, ARRAYSIZE(szPat), L"%s\\rbf*.tmp", szCfg);
    hFind = FindFirstFileW(szPat, &fd);
    szFile[0] = 0;
    if (hFind != INVALID_HANDLE_VALUE)
    {
        int n = 0;

        do
        {
            if (!n)
                StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\%s", szCfg, fd.cFileName);
            n++;
            PUT(L"backup=%s attrs=%lx size=%lu\n", fd.cFileName, fd.dwFileAttributes, fd.nFileSizeLow);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
        PUT(L"backups=%d\n", n);
    }
    else
        PUT(L"backups=0\n");
    if (szFile[0])
    {
        WCHAR szText[128];

        ReadLarge(szFile, szText, ARRAYSIZE(szText));
        PUT(L"content=%s\n", szText);
    }

    /* what a standard user can do in the folder */
    if (szUser[0] && szFile[0] && BecomeUser(szUser, &hToken))
    {
        HANDLE h;
        WCHAR szNew[MAX_PATH], szMoved[MAX_PATH];

        StringCchPrintfW(szNew, ARRAYSIZE(szNew), L"%s\\user.txt", szCfg);
        StringCchPrintfW(szMoved, ARRAYSIZE(szMoved), L"%s.moved", szCfg);
        h = CreateFileW(szFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        dwErr = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        PUT(L"user_read=%lu\n", dwErr);
        h = CreateFileW(szFile, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        dwErr = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        PUT(L"user_write=%lu\n", dwErr);
        h = CreateFileW(szNew, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        dwErr = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(szNew); }
        PUT(L"user_create=%lu\n", dwErr);
        dwErr = DeleteFileW(szFile) ? 0 : GetLastError();
        PUT(L"user_delete=%lu\n", dwErr);
        dwErr = MoveFileW(szCfg, szMoved) ? 0 : GetLastError();
        if (!dwErr) MoveFileW(szMoved, szCfg);
        PUT(L"user_rename=%lu\n", dwErr);
        hFind = FindFirstFileW(szPat, &fd);
        dwErr = hFind == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (hFind != INVALID_HANDLE_VALUE) FindClose(hFind);
        PUT(L"user_list=%lu\n", dwErr);
        RevertToSelf();
        CloseHandle(hToken);
    }
    CloseHandle(hOut);
    ExitProcess(1);
}

/* The access list of a file as a string, "" when it cannot be read */
static void GetDaclString(LPCWSTR pszPath, WCHAR *pszSd, DWORD cchSd)
{
    PSECURITY_DESCRIPTOR pSd = NULL;
    LPWSTR psz = NULL;

    pszSd[0] = UNICODE_NULL;
    if (GetNamedSecurityInfoW((LPWSTR)pszPath, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL,
                              &pSd) != ERROR_SUCCESS)
        return;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(pSd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &psz, NULL))
    {
        StringCchCopyW(pszSd, cchSd, psz);
        LocalFree(psz);
    }
    LocalFree(pSd);
}

/* What the user can do with a file: 0 when it can open it for reading, the error otherwise */
static DWORD UserReadError(LPCWSTR pszUser, LPCWSTR pszPath)
{
    HANDLE hToken, hFile;
    DWORD dwErr;

    if (!BecomeUser(pszUser, &hToken))
        return (DWORD)-1;
    hFile = CreateFileW(pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        0, NULL);
    dwErr = hFile == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
    RevertToSelf();
    CloseHandle(hToken);
    return dwErr;
}

/* A file that only SYSTEM, the Administrators and the user can open */
static BOOL MakePrivate(LPCWSTR pszPath, LPCWSTR pszUser)
{
    BYTE sid[SECURITY_MAX_SID_SIZE];
    WCHAR szDomain[64], szSddl[256];
    LPWSTR pszSid = NULL;
    DWORD cbSid = sizeof(sid), cchDomain = ARRAYSIZE(szDomain);
    SID_NAME_USE use;
    PSECURITY_DESCRIPTOR pSd = NULL;
    BOOL bOk;

    if (!LookupAccountNameW(NULL, pszUser, sid, &cbSid, szDomain, &cchDomain, &use) || !ConvertSidToStringSidW(sid, &pszSid))
        return FALSE;
    StringCchPrintfW(szSddl, ARRAYSIZE(szSddl), L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;%s)", pszSid);
    LocalFree(pszSid);
    bOk = ConvertStringSecurityDescriptorToSecurityDescriptorW(szSddl, SDDL_REVISION_1, &pSd, NULL) &&
          SetFileSecurityW(pszPath, DACL_SECURITY_INFORMATION, pSd);
    LocalFree(pSd);
    return bOk;
}

/* The probe of an installation run by a standard user, run by its failing action: how many backups are next to the file
   and whether another standard user can read one. argv: test name, result file, directory, the other user. */
START_TEST(RollbackUserProbe)
{
    WCHAR *argv[8], szCmdLine[3 * MAX_PATH], szPat[MAX_PATH], szFile[MAX_PATH] = L"", szLine[512];
    WIN32_FIND_DATAW fd;
    HANDLE hOut, hFind;
    DWORD cb;
    char buf[1024];
    int argc, n = 0, cch;

    StringCchCopyW(szCmdLine, ARRAYSIZE(szCmdLine), GetCommandLineW());
    argc = SplitCommandLine(szCmdLine, argv, ARRAYSIZE(argv));
    if (argc < 5)
        ExitProcess(1);
    hOut = CreateFileW(argv[2], GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hOut == INVALID_HANDLE_VALUE)
        ExitProcess(1);
    StringCchPrintfW(szPat, ARRAYSIZE(szPat), L"%s\\rbf*.tmp", argv[3]);
    hFind = FindFirstFileW(szPat, &fd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!n++)
                StringCchPrintfW(szFile, ARRAYSIZE(szFile), L"%s\\%s", argv[3], fd.cFileName);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    StringCchPrintfW(szLine, ARRAYSIZE(szLine), L"backups=%d\nother_read=%ld\n", n,
                     szFile[0] ? (LONG)UserReadError(argv[4], szFile) : -2L);
    cch = WideCharToMultiByte(CP_ACP, 0, szLine, -1, buf, sizeof(buf), NULL, NULL) - 1;
    if (cch > 0)
        WriteFile(hOut, buf, cch, &cb, NULL);
    CloseHandle(hOut);
    ExitProcess(1);
}

/* msiexec run as a standard user; returns its exit code */
static DWORD RunMsiexecAs(LPCWSTR pszUser, LPCWSTR pszPkg)
{
    WCHAR szLine[4 * MAX_PATH], szSys[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD dwExit = (DWORD)-1;

    GetSystemDirectoryW(szSys, ARRAYSIZE(szSys));
    StringCchPrintfW(szLine, ARRAYSIZE(szLine), L"\"%s\\msiexec.exe\" /i \"%s\" /qn INSTALLDIR=\"%s\" MVSRC=\"%s\"",
                     szSys, pszPkg, g_target, g_mvsrc);
    if (!CreateProcessWithLogonW(pszUser, L".", g_password, LOGON_WITH_PROFILE, NULL, szLine, CREATE_NO_WINDOW, NULL,
                                 szSys, &si, &pi))
    {
        trace("CreateProcessWithLogonW failed: %lu\n", GetLastError());
        return dwExit;
    }
    if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &dwExit);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return dwExit;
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
    StringCchCopyW(g_cmd, ARRAYSIZE(g_cmd), szCmd);
    GetModuleFileNameW(NULL, g_exe, ARRAYSIZE(g_exe));
    GetSystemWindowsDirectoryW(g_cfg, ARRAYSIZE(g_cfg));
    g_cfg[3] = 0;
    StringCchCatW(g_cfg, ARRAYSIZE(g_cfg), L"Config.Msi");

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
                     L"\"%s\" /c rmdir /s /q \"%s\" & mklink /j \"%s\" \"%s\" & exit 1",
                     szCmd, g_target, g_target, g_victim);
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

    /* the backups are in the protected folder: its owner and access list, what a standard user can do there, and the
       folder is gone when the installation is over */
    CleanUp();
    ForgetFolder(g_cfg);
    {
        static const WCHAR szProbeUser[] = L"rbprobe";
        BOOL bUser = AddTestUser(szProbeUser);
        WCHAR szProbe[6 * MAX_PATH], szResult[MAX_PATH], szText[4001];

        if (Prepare())
        {
            StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s\\probe.txt", g_base);
            DeleteFileW(szResult);
            StringCchPrintfW(szProbe, ARRAYSIZE(szProbe), L"\"%s\" RollbackBackupProbe \"%s\" %s", g_exe, szResult,
                             bUser ? szProbeUser : L"");
            r = Install(szProbe);
            ok(r == ERROR_INSTALL_FAILURE, "probe: MsiInstallProductW returned %u\n", r);
            ReadLarge(szResult, szText, ARRAYSIZE(szText));
            ok(wcsstr(szText, L"folder=directory\n") != NULL, "probe: the backup folder is not a directory: %S\n", szText);
            ok(wcsstr(szText, L"security=O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)\n") != NULL ||
               wcsstr(szText, L"security=O:BAD:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)\n") != NULL,
               "probe: owner or access list of the backup folder: %S\n", szText);
            ok(wcsstr(szText, L"backups=1\n") != NULL, "probe: expected one backup in the folder: %S\n", szText);
            ok(wcsstr(szText, L" attrs=6 ") != NULL || wcsstr(szText, L" attrs=26 ") != NULL, "probe: the backup is not hidden and system: %S\n", szText);
            ok(wcsstr(szText, L"content=old\n") != NULL, "probe: the backup does not hold the old file: %S\n", szText);
            if (bUser)
            {
                ok(wcsstr(szText, L"user_read=5\n") != NULL, "probe: a standard user can read a backup: %S\n", szText);
                ok(wcsstr(szText, L"user_write=5\n") != NULL, "probe: a standard user can write a backup: %S\n", szText);
                ok(wcsstr(szText, L"user_create=5\n") != NULL, "probe: a standard user can add a file: %S\n", szText);
                ok(wcsstr(szText, L"user_delete=5\n") != NULL, "probe: a standard user can delete a backup: %S\n", szText);
                ok(wcsstr(szText, L"user_rename=5\n") != NULL, "probe: a standard user can rename the folder: %S\n", szText);
                ok(wcsstr(szText, L"user_list=5\n") != NULL, "probe: a standard user can list the folder: %S\n", szText);
            }
            else
                skip("probe: no standard user\n");
            ReadText(g_target, L"b.txt", szText, 128);
            ok(!wcscmp(szText, L"old"), "probe: b.txt is '%S' after the rollback\n", szText);
            ok(GetFileAttributesW(g_cfg) == INVALID_FILE_ATTRIBUTES, "probe: the backup folder is still there (0x%lx)\n", GetFileAttributesW(g_cfg));
        }
        else
            skip("probe: cannot prepare the directories (%lu)\n", GetLastError());
        if (bUser)
            DelTestUser(szProbeUser);
    }

    /* a successful installation replaces the file, keeps no backup and leaves no folder */
    CleanUp();
    if (Prepare())
    {
        WCHAR szOk[2 * MAX_PATH], szText[128];

        StringCchPrintfW(szOk, ARRAYSIZE(szOk), L"\"%s\" /c exit 0", szCmd);
        r = Install(szOk);
        ok(r == ERROR_SUCCESS, "success: MsiInstallProductW returned %u\n", r);
        ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
        ok(!wcscmp(szText, CONTENT_B), "success: b.txt is '%S'\n", szText);
        ok(GetFileAttributesW(g_cfg) == INVALID_FILE_ATTRIBUTES, "success: the backup folder is still there\n");
        ok(CountBackups(g_target) == 0, "success: %d backup copies in the target directory\n", CountBackups(g_target));
    }
    else
        skip("success: cannot prepare the directories (%lu)\n", GetLastError());

    /* a folder of that name that a standard user made is not used, and not changed; the rollback still works */
    CleanUp();
    ForgetFolder(g_cfg);
    {
        static const WCHAR szUser[] = L"rbhostile";
        HANDLE hToken;
        WCHAR szText[128];

        if (!AddTestUser(szUser))
            skip("hostile folder: no standard user\n");
        else if (!Prepare())
            skip("hostile folder: cannot prepare the directories (%lu)\n", GetLastError());
        else if (!BecomeUser(szUser, &hToken))
            skip("hostile folder: cannot become the user (%lu)\n", GetLastError());
        else
        {
            BOOL bMade = CreateDirectoryW(g_cfg, NULL);

            if (bMade)
                WriteText(g_cfg, L"x.txt", L"user-file");
            RevertToSelf();
            CloseHandle(hToken);
            if (!bMade)
                skip("hostile folder: the user cannot make a folder at the root (%lu)\n", GetLastError());
            else
            {
                WCHAR szResult[MAX_PATH], szProbe[4001];

                /* the probe looks into the folder while the installation runs */
                StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s\\probe.txt", g_base);
                DeleteFileW(szResult);
                StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" RollbackBackupProbe \"%s\"", g_exe, szResult);
                r = Install(szFail);
                ok(r == ERROR_INSTALL_FAILURE, "hostile folder: MsiInstallProductW returned %u\n", r);
                ReadLarge(szResult, szProbe, ARRAYSIZE(szProbe));
                ok(wcsstr(szProbe, L"backups=0\n") != NULL, "hostile folder: a backup was put in the folder of the user: %S\n", szProbe);
                ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
                ok(!wcscmp(szText, L"old"), "hostile folder: b.txt is '%S' after the rollback\n", szText);
                ReadText(g_cfg, L"x.txt", szText, ARRAYSIZE(szText));
                ok(!wcscmp(szText, L"user-file"), "hostile folder: the folder of the user was changed ('%S')\n", szText);
                ok(CountBackups(g_cfg) == 0, "hostile folder: %d backups in the folder of the user\n", CountBackups(g_cfg));
            }
            ForgetFolder(g_cfg);
        }
        DelTestUser(szUser);
    }

    /* a folder of that name that a standard user made with the access list of the protected folder: the user stays its
       owner (and can give itself access at any time), so it is not used either */
    CleanUp();
    ForgetFolder(g_cfg);
    {
        static const WCHAR szUser[] = L"rbowner";
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        HANDLE hToken;
        BOOL bMade = FALSE;

        if (!AddTestUser(szUser))
            skip("owned folder: no standard user\n");
        else if (!Prepare())
            skip("owned folder: cannot prepare the directories (%lu)\n", GetLastError());
        else if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1,
                                                                       &sa.lpSecurityDescriptor, NULL) ||
                 !BecomeUser(szUser, &hToken))
            skip("owned folder: cannot become the user (%lu)\n", GetLastError());
        else
        {
            bMade = CreateDirectoryW(g_cfg, &sa);
            RevertToSelf();
            CloseHandle(hToken);
            if (!bMade)
                skip("owned folder: the user cannot make a folder at the root (%lu)\n", GetLastError());
            else
            {
                WCHAR szResult[MAX_PATH], szProbe[4001], szText[128];

                StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s\\probe.txt", g_base);
                DeleteFileW(szResult);
                StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" RollbackBackupProbe \"%s\"", g_exe, szResult);
                r = Install(szFail);
                ok(r == ERROR_INSTALL_FAILURE, "owned folder: MsiInstallProductW returned %u\n", r);
                ReadLarge(szResult, szProbe, ARRAYSIZE(szProbe));
                ok(wcsstr(szProbe, L"backups=0\n") != NULL, "owned folder: a backup was put in a folder a user owns: %S\n", szProbe);
                ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
                ok(!wcscmp(szText, L"old"), "owned folder: b.txt is '%S' after the rollback\n", szText);
            }
            ForgetFolder(g_cfg);
        }
        LocalFree(sa.lpSecurityDescriptor);
        DelTestUser(szUser);
    }

    /* a folder of that name that an administrator made, that standard users can write: not used, not changed */
    CleanUp();
    ForgetFolder(g_cfg);
    if (Prepare())
    {
        static const WCHAR szSddl[] = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;BU)";
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        WCHAR szResult[MAX_PATH], szProbe[4001], szText[128];

        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(szSddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL) &&
            CreateDirectoryW(g_cfg, &sa) && WriteText(g_cfg, L"x.txt", L"admin-file"))
        {
            StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s\\probe.txt", g_base);
            DeleteFileW(szResult);
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" RollbackBackupProbe \"%s\"", g_exe, szResult);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "loose folder: MsiInstallProductW returned %u\n", r);
            ReadLarge(szResult, szProbe, ARRAYSIZE(szProbe));
            ok(wcsstr(szProbe, L"backups=0\n") != NULL, "loose folder: a backup was put in a folder users can write: %S\n", szProbe);
            ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"old"), "loose folder: b.txt is '%S' after the rollback\n", szText);
            ReadText(g_cfg, L"x.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"admin-file"), "loose folder: the folder was changed ('%S')\n", szText);
        }
        else
            skip("loose folder: cannot make the folder (%lu)\n", GetLastError());
        LocalFree(sa.lpSecurityDescriptor);
        ForgetFolder(g_cfg);
    }
    else
        skip("loose folder: cannot prepare the directories (%lu)\n", GetLastError());

    /* an administrator's installation does not act on the registry journal of backups (a key a user may be able to
       write): a file it names, of a process that is gone, is left alone */
    CleanUp();
    ForgetFolder(g_cfg);
    if (Prepare())
    {
        static const WCHAR szJournal[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\RosPendingBackups";
        WCHAR szPath[MAX_PATH], szData[64], szText[128];
        HKEY hKey;
        LONG res;

        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\rbf1A2B.tmp", g_victim);
        WriteText(g_victim, L"rbf1A2B.tmp", L"named-by-journal");
        res = RegCreateKeyExW(HKEY_LOCAL_MACHINE, szJournal, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &hKey, NULL);
        if (!res)
        {
            StringCchPrintfW(szData, ARRAYSIZE(szData), L"%lu|x", 0x7ffffff0ul);
            RegSetValueExW(hKey, szPath, 0, REG_SZ, (BYTE *)szData, (lstrlenW(szData) + 1) * sizeof(WCHAR));
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "journal: MsiInstallProductW returned %u\n", r);
            ReadText(g_victim, L"rbf1A2B.tmp", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"named-by-journal"), "journal: an administrator's installation deleted a file the journal names ('%S')\n", szText);
            RegDeleteValueW(hKey, szPath);
            RegCloseKey(hKey);
        }
        else
            skip("journal: cannot open the key (%ld)\n", res);
    }
    else
        skip("journal: cannot prepare the directories (%lu)\n", GetLastError());

    /* a junction of that name: nothing is put behind it */
    CleanUp();
    ForgetFolder(g_cfg);
    if (Prepare())
    {
        WCHAR szLine[3 * MAX_PATH], szText[128];

        StringCchPrintfW(szLine, ARRAYSIZE(szLine), L"mklink /j \"%s\" \"%s\"", g_cfg, g_victim);
        RunCmd(szLine);
        if (!(GetFileAttributesW(g_cfg) & FILE_ATTRIBUTE_REPARSE_POINT))
            skip("junction folder: the junction was not made\n");
        else
        {
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "junction folder: MsiInstallProductW returned %u\n", r);
            ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"old"), "junction folder: b.txt is '%S' after the rollback\n", szText);
            ok(CountBackups(g_victim) == 0, "junction folder: %d backups were put behind the junction\n", CountBackups(g_victim));
            ReadText(g_victim, L"a.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"precious-a"), "junction folder: a file behind the junction changed ('%S')\n", szText);
        }
        ForgetFolder(g_cfg);
    }
    else
        skip("junction folder: cannot prepare the directories (%lu)\n", GetLastError());

    /* the backups of an installation that was stopped are deleted by the next one, the others stay */
    CleanUp();
    ForgetFolder(g_cfg);
    if (Prepare())
    {
        static const WCHAR szSddl[] = L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        WCHAR szOwn[40], szText[128];

        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(szSddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL) &&
            CreateDirectoryW(g_cfg, &sa))
        {
            StringCchPrintfW(szOwn, ARRAYSIZE(szOwn), L"rbf%08lX0001.tmp", GetCurrentProcessId());
            WriteText(g_cfg, L"rbf000000000001.tmp", L"stale");  /* no such process */
            WriteText(g_cfg, szOwn, L"running");              /* a process that runs */
            WriteText(g_cfg, L"keep.txt", L"other");
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "stale: MsiInstallProductW returned %u\n", r);
            ReadText(g_cfg, L"rbf000000000001.tmp", szText, ARRAYSIZE(szText));
            ok(!szText[0], "stale: the backup of a stopped installation was not deleted ('%S')\n", szText);
            ReadText(g_cfg, szOwn, szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"running"), "stale: the backup of a running process was deleted ('%S')\n", szText);
            ReadText(g_cfg, L"keep.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"other"), "stale: a file that is no backup was deleted ('%S')\n", szText);
            ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"old"), "stale: b.txt is '%S' after the rollback\n", szText);
        }
        else
            skip("stale: cannot make the folder (%lu)\n", GetLastError());
        LocalFree(sa.lpSecurityDescriptor);
        ForgetFolder(g_cfg);
    }
    else
        skip("stale: cannot prepare the directories (%lu)\n", GetLastError());

    /* the file that the rollback gives back keeps the access list it had: a standard user who could read it still can */
    CleanUp();
    ForgetFolder(g_cfg);
    if (Prepare())
    {
        static const WCHAR szUser[] = L"rbacl";
        BOOL bUser = AddTestUser(szUser);
        WCHAR szPath[MAX_PATH], szBefore[512], szAfter[512];
        PSECURITY_DESCRIPTOR pSd = NULL;

        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\b.txt", g_target);
        if (bUser &&
            ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;BU)", SDDL_REVISION_1,
                                                                 &pSd, NULL) &&
            SetFileSecurityW(szPath, DACL_SECURITY_INFORMATION, pSd) && UserReadError(szUser, szPath) == 0)
        {
            GetDaclString(szPath, szBefore, ARRAYSIZE(szBefore));
            StringCchPrintfW(szFail, ARRAYSIZE(szFail), L"\"%s\" /c exit 1", szCmd);
            r = Install(szFail);
            ok(r == ERROR_INSTALL_FAILURE, "acl: MsiInstallProductW returned %u\n", r);
            ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
            ok(!wcscmp(szText, L"old"), "acl: b.txt is '%S' after the rollback\n", szText);
            GetDaclString(szPath, szAfter, ARRAYSIZE(szAfter));
            ok(!wcscmp(szBefore, szAfter), "acl: b.txt had %S, after the rollback %S\n", szBefore, szAfter);
            ok(UserReadError(szUser, szPath) == 0, "acl: a standard user cannot read b.txt after the rollback (%lu)\n",
               UserReadError(szUser, szPath));
        }
        else
            skip("acl: cannot set up the file (%lu)\n", GetLastError());
        LocalFree(pSd);
        if (bUser)
            DelTestUser(szUser);
    }
    else
        skip("acl: cannot prepare the directories (%lu)\n", GetLastError());

    /* an installation run by a standard user (msiexec as the user) into a directory that another standard user can write
       too: a failed one gives the old file back with its own access list, nobody else can read the backup while it
       exists, and a successful one replaces the file */
    CleanUp();
    ForgetFolder(g_cfg);
    {
        static const WCHAR szUser[] = L"rbinst", szOther[] = L"rbother";
        WCHAR szRoot[MAX_PATH], szPkg[MAX_PATH], szPath[MAX_PATH], szResult[MAX_PATH], szProbe[6 * MAX_PATH], szOut[512];
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        BOOL bUser = AddTestUser(szUser), bOther = AddTestUser(szOther);
        DWORD dwExit;

        StringCchCopyW(szRoot, ARRAYSIZE(szRoot), g_cfg);
        StringCchCopyW(szRoot + 3, ARRAYSIZE(szRoot) - 3, L"msirbuser");
        StringCchPrintfW(g_base, ARRAYSIZE(g_base), L"%s\\b", szRoot);
        StringCchPrintfW(g_pkgdir, ARRAYSIZE(g_pkgdir), L"%s\\pkg", g_base);
        StringCchPrintfW(g_target, ARRAYSIZE(g_target), L"%s\\target", g_base);
        StringCchPrintfW(g_victim, ARRAYSIZE(g_victim), L"%s\\victim", g_base);
        StringCchPrintfW(g_mvsrc, ARRAYSIZE(g_mvsrc), L"%s\\mvsrc", g_base);
        StringCchPrintfW(szPkg, ARRAYSIZE(szPkg), L"%s\\rb.msi", g_pkgdir);
        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\b.txt", g_target);
        StringCchPrintfW(szResult, ARRAYSIZE(szResult), L"%s\\probe.txt", g_base);
        if (bUser && bOther &&
            ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;AU)",
                                                                 SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL) &&
            (CreateDirectoryW(szRoot, &sa) || GetLastError() == ERROR_ALREADY_EXISTS) && Prepare() &&
            MakePrivate(szPath, szUser) && UserReadError(szOther, szPath) != 0)
        {
            GetDaclString(szPath, szOut, ARRAYSIZE(szOut));
            StringCchPrintfW(szProbe, ARRAYSIZE(szProbe), L"\"%s\" RollbackUserProbe \"%s\" \"%s\" %s", g_exe, szResult,
                             g_target, szOther);
            if (CreatePackage(szPkg, szProbe))
            {
                WCHAR szAfter[512];

                dwExit = RunMsiexecAs(szUser, szPkg);
                ok(dwExit == ERROR_INSTALL_FAILURE, "user: msiexec returned %lu\n", dwExit);
                ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
                ok(!wcscmp(szText, L"old"), "user: b.txt is '%S' after the rollback\n", szText);
                ReadLarge(szResult, szProbe, ARRAYSIZE(szProbe));
                trace("user: probe %S", szProbe);
                ok(wcsstr(szProbe, L"backups=0\n") != NULL || wcsstr(szProbe, L"other_read=5\n") != NULL,
                   "user: another standard user can read the backup next to the file: %S\n", szProbe);
                GetDaclString(szPath, szAfter, ARRAYSIZE(szAfter));
                ok(!wcscmp(szOut, szAfter), "user: b.txt had %S, after the rollback %S\n", szOut, szAfter);
                ok(UserReadError(szOther, szPath) != 0, "user: another standard user can read b.txt after the rollback\n");
                ok(CountBackups(g_target) == 0, "user: %d backup copies left\n", CountBackups(g_target));
            }
            StringCchPrintfW(szProbe, ARRAYSIZE(szProbe), L"\"%s\" /c exit 0", szCmd);
            if (CreatePackage(szPkg, szProbe))
            {
                dwExit = RunMsiexecAs(szUser, szPkg);
                ok(dwExit == ERROR_SUCCESS, "user success: msiexec returned %lu\n", dwExit);
                ReadText(g_target, L"b.txt", szText, ARRAYSIZE(szText));
                ok(!wcscmp(szText, CONTENT_B), "user success: b.txt is '%S'\n", szText);
                ok(CountBackups(g_target) == 0, "user success: %d backup copies left\n", CountBackups(g_target));
            }
        }
        else
            skip("user: cannot set up the users or the directories (%lu)\n", GetLastError());
        LocalFree(sa.lpSecurityDescriptor);
        CleanUp();
        RemoveDirectoryW(szRoot);
        if (bUser)
            DelTestUser(szUser);
        if (bOther)
            DelTestUser(szOther);
    }

    CleanUp();
}
