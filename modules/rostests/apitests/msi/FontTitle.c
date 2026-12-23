/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The title RegisterFonts gives a font whose FontTitle is empty: read from the font file, collections too
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * Each package installs one small file made here. It holds only what the title is read from: the offset table, a name
 * table and, for a collection, the collection header. None of them can be drawn with.
 * Documented is that the title is read from the font file when FontTitle is empty, for TrueType fonts and collections.
 * The form "Name 1 & Name 2 (TrueType)" is the one the registry of Windows shows for its own collections. That the name
 * in US English is preferred, and what happens to damaged files, are ours: not measured on Windows.
 * Needs an elevated administrator and the Installer service; not run on the Windows reference (it would install a
 * product there).
 */

#include <apitest.h>

#include <winnls.h>
#include <winreg.h>
#include <wtypes.h>
#include <msi.h>
#include <msidefs.h>
#include <msiquery.h>
#include <strsafe.h>

#ifdef _WIN64
#define TEST_TEMPLATE L"x64;1033"
#define TEST_COMPONENT_ATTRIBUTES 256
#else
#define TEST_TEMPLATE L"Intel;1033"
#define TEST_COMPONENT_ATTRIBUTES 0
#endif

#define LANG_ENUS 0x0409
#define LANG_ENGB 0x0809
#define LANG_FRFR 0x040C
#define LANG_JAJP 0x0411

static WCHAR g_szProduct[40], g_szComponent[40], g_szDir[MAX_PATH];
static WCHAR g_szMany[513];         /* as many names as fit into 512 characters */

/* ---- the font files ---- */

typedef struct
{
    WORD Platform, Encoding, Language, Id;
    const char *Text;
} NAME;

typedef struct
{
    BYTE Data[4096];
    DWORD Size;
} FONTFILE;

static void Put16(FONTFILE *pFile, DWORD Offset, DWORD Value)
{
    pFile->Data[Offset] = (BYTE)(Value >> 8);
    pFile->Data[Offset + 1] = (BYTE)Value;
}

static void Put32(FONTFILE *pFile, DWORD Offset, DWORD Value)
{
    Put16(pFile, Offset, Value >> 16);
    Put16(pFile, Offset + 2, Value & 0xFFFF);
}

/* Places in a font that starts at 0 */
#define DIR_NAME_OFFSET     20
#define DIR_NAME_LENGTH     24
#define NAMES_COUNT         30
#define NAMES_STORAGE       32
#define RECORD(i, field)    (34 + (i) * 12 + (field))
#define RECORD_LENGTH       8
#define RECORD_OFFSET       10

/* Append a font with one table, the name table. Returns where it starts. */
static DWORD AddFont(FONTFILE *pFile, const NAME *pNames, DWORD cNames)
{
    DWORD Start = pFile->Size, Table = Start + 28, Storage = 6 + cNames * 12, Used = 0, i, j;

    Put32(pFile, Start, 0x00010000);
    Put16(pFile, Start + 4, 1);
    memcpy(&pFile->Data[Start + 12], "name", 4);
    Put32(pFile, Start + 20, Table);
    Put16(pFile, Table + 2, cNames);
    Put16(pFile, Table + 4, Storage);
    for (i = 0; i < cNames; i++)
    {
        DWORD Record = Table + 6 + i * 12, cch = lstrlenA(pNames[i].Text);

        Put16(pFile, Record, pNames[i].Platform);
        Put16(pFile, Record + 2, pNames[i].Encoding);
        Put16(pFile, Record + 4, pNames[i].Language);
        Put16(pFile, Record + 6, pNames[i].Id);
        Put16(pFile, Record + 8, cch * 2);
        Put16(pFile, Record + 10, Used);
        for (j = 0; j < cch; j++, Used += 2)
            Put16(pFile, Table + Storage + Used, (BYTE)pNames[i].Text[j]);
    }
    Put32(pFile, Start + 24, Storage + Used);
    pFile->Size = Table + Storage + Used;
    return Start;
}

static void StartCollection(FONTFILE *pFile, DWORD cFonts)
{
    memcpy(pFile->Data, "ttcf", 4);
    Put32(pFile, 4, 0x00010000);
    Put32(pFile, 8, cFonts);
    pFile->Size = 12 + cFonts * 4;
}

static void AddToCollection(FONTFILE *pFile, DWORD iFont, const NAME *pNames, DWORD cNames)
{
    DWORD Start = AddFont(pFile, pNames, cNames);
    Put32(pFile, 12 + iFont * 4, Start);
}

static const NAME s_One[] = { { 3, 1, LANG_ENUS, 1, "Family" }, { 3, 1, LANG_ENUS, 4, "Msi Test One" } };
static const NAME s_Two[] = { { 1, 0, 0, 4, "Mac" }, { 3, 1, LANG_FRFR, 4, "Msi Test Deux" }, { 3, 1, LANG_ENUS, 4, "Msi Test Two" }, { 3, 1, LANG_JAJP, 4, "Msi Test Ni" } };
static const NAME s_British[] = { { 3, 1, LANG_FRFR, 4, "Msi Test Trois" }, { 3, 1, LANG_ENGB, 4, "Msi Test Three" } };
static const NAME s_French[] = { { 3, 1, LANG_FRFR, 4, "Msi Test Quatre" }, { 3, 1, LANG_JAJP, 4, "Msi Test Yon" } };
static const NAME s_Symbol[] = { { 3, 0, LANG_ENUS, 4, "Msi Test Symbol" } };
static const NAME s_NoFull[] = { { 3, 1, LANG_ENUS, 1, "Family" } };
static const NAME s_A[] = { { 3, 1, LANG_ENUS, 4, "Msi Test A" } };
static const NAME s_B[] = { { 3, 1, LANG_FRFR, 4, "Msi Test B fr" }, { 3, 1, LANG_ENUS, 4, "Msi Test B" } };
static const NAME s_C[] = { { 3, 1, LANG_ENUS, 4, "Msi Test C" } };

static void MakeOne(FONTFILE *f)        { AddFont(f, s_One, ARRAYSIZE(s_One)); }
static void MakeTwo(FONTFILE *f)        { AddFont(f, s_Two, ARRAYSIZE(s_Two)); }
static void MakeBritish(FONTFILE *f)    { AddFont(f, s_British, ARRAYSIZE(s_British)); }
static void MakeFrench(FONTFILE *f)     { AddFont(f, s_French, ARRAYSIZE(s_French)); }
static void MakeSymbol(FONTFILE *f)     { AddFont(f, s_Symbol, ARRAYSIZE(s_Symbol)); }
static void MakeOpenType(FONTFILE *f)   { AddFont(f, s_C, ARRAYSIZE(s_C)); memcpy(f->Data, "OTTO", 4); }
static void MakeNoFull(FONTFILE *f)     { AddFont(f, s_NoFull, ARRAYSIZE(s_NoFull)); }

static void MakeCollection(FONTFILE *f)
{
    StartCollection(f, 3);
    AddToCollection(f, 0, s_A, ARRAYSIZE(s_A));
    AddToCollection(f, 1, s_B, ARRAYSIZE(s_B));
    AddToCollection(f, 2, s_C, ARRAYSIZE(s_C));
}
static void MakeCollectionOfOne(FONTFILE *f)
{
    StartCollection(f, 1);
    AddToCollection(f, 0, s_B, ARRAYSIZE(s_B));
}
/* The second font has no full name, the third lies behind the end of the file: the others give the title */
static void MakeCollectionGaps(FONTFILE *f)
{
    StartCollection(f, 4);
    AddToCollection(f, 0, s_A, ARRAYSIZE(s_A));
    AddToCollection(f, 1, s_NoFull, ARRAYSIZE(s_NoFull));
    AddToCollection(f, 3, s_C, ARRAYSIZE(s_C));
    Put32(f, 12 + 2 * 4, 0xFFFFFFF0);
}
/* Very many fonts: a long title would stop the loading of the fonts that follow it in the registry */
static void MakeCollectionMany(FONTFILE *f)
{
    DWORD i;

    StartCollection(f, 200);
    AddToCollection(f, 0, s_A, ARRAYSIZE(s_A));
    for (i = 1; i < 200; i++)
        memcpy(&f->Data[12 + i * 4], &f->Data[12], 4);
}
static void MakeLongName(FONTFILE *f)
{
    static char s_Long[801];
    NAME Name = { 3, 1, LANG_ENUS, 4, s_Long };

    memset(s_Long, 'L', sizeof(s_Long) - 1);
    AddFont(f, &Name, 1);
}
static void MakeCollectionCount(FONTFILE *f)    { MakeCollection(f); Put32(f, 8, 0xFFFFFFFF); }
static void MakeCollectionSelf(FONTFILE *f)     { StartCollection(f, 2); }
static void MakeCollectionCut(FONTFILE *f)      { StartCollection(f, 2); f->Size = 14; }

static void MakeShort(FONTFILE *f)              { MakeOne(f); f->Size = 7; }
static void MakeTableCount(FONTFILE *f)         { MakeOne(f); Put16(f, 4, 0xFFFF); }
static void MakeTableBehind(FONTFILE *f)        { MakeOne(f); Put32(f, DIR_NAME_OFFSET, 0xFFFFFFF0); }
static void MakeTableLong(FONTFILE *f)          { MakeOne(f); Put32(f, DIR_NAME_LENGTH, 0xFFFFFFF0); }
static void MakeTableTiny(FONTFILE *f)          { MakeOne(f); Put32(f, DIR_NAME_LENGTH, 4); }
static void MakeNameCount(FONTFILE *f)          { MakeOne(f); Put16(f, NAMES_COUNT, 0xFFFF); }
static void MakeStorage(FONTFILE *f)            { MakeOne(f); Put16(f, NAMES_STORAGE, 0xFFFF); }
static void MakeNoTables(FONTFILE *f)           { MakeOne(f); Put16(f, 4, 0); }
/* A bad US English record does not hide a good one of another language: too long, behind the table, odd length, empty */
static void MakeBadLength(FONTFILE *f)          { MakeTwo(f); Put16(f, RECORD(2, RECORD_LENGTH), 0xFFFE); }
static void MakeBadOffset(FONTFILE *f)          { MakeTwo(f); Put16(f, RECORD(2, RECORD_OFFSET), 0xFFFF); }
static void MakeOddLength(FONTFILE *f)          { MakeTwo(f); Put16(f, RECORD(2, RECORD_LENGTH), 5); }
static void MakeNoLength(FONTFILE *f)           { MakeTwo(f); Put16(f, RECORD(2, RECORD_LENGTH), 0); }

static const struct
{
    LPCWSTR File;
    void (*Make)(FONTFILE *);
    LPCWSTR Title;                  /* NULL: no value */
} s_Files[] =
{
    { L"collmany.ttc", MakeCollectionMany,  g_szMany },
    { L"longname.ttf", MakeLongName,        NULL },
    { L"one.ttf",      MakeOne,             L"Msi Test One (TrueType)" },
    { L"two.ttf",      MakeTwo,             L"Msi Test Two (TrueType)" },
    { L"british.ttf",  MakeBritish,         L"Msi Test Three (TrueType)" },
    { L"french.ttf",   MakeFrench,          L"Msi Test Quatre (TrueType)" },
    { L"symbol.ttf",   MakeSymbol,          L"Msi Test Symbol (TrueType)" },
    { L"opentype.otf", MakeOpenType,        L"Msi Test C (TrueType)" },
    { L"coll.ttc",     MakeCollection,      L"Msi Test A & Msi Test B & Msi Test C (TrueType)" },
    { L"collone.ttc",  MakeCollectionOfOne, L"Msi Test B (TrueType)" },
    { L"collgaps.ttc", MakeCollectionGaps,  L"Msi Test A & Msi Test C (TrueType)" },
    { L"badlen.ttf",   MakeBadLength,       L"Msi Test Deux (TrueType)" },
    { L"badoff.ttf",   MakeBadOffset,       L"Msi Test Deux (TrueType)" },
    { L"oddlen.ttf",   MakeOddLength,       L"Msi Test Deux (TrueType)" },
    { L"nolen.ttf",    MakeNoLength,        L"Msi Test Deux (TrueType)" },
    { L"nofull.ttf",   MakeNoFull,          NULL },
    { L"collcnt.ttc",  MakeCollectionCount, NULL },
    { L"collself.ttc", MakeCollectionSelf,  NULL },
    { L"collcut.ttc",  MakeCollectionCut,   NULL },
    { L"short.ttf",    MakeShort,           NULL },
    { L"tabcnt.ttf",   MakeTableCount,      NULL },
    { L"tabbeh.ttf",   MakeTableBehind,     NULL },
    { L"tablong.ttf",  MakeTableLong,       NULL },
    { L"tabtiny.ttf",  MakeTableTiny,       NULL },
    { L"tabnone.ttf",  MakeNoTables,        NULL },
    { L"namecnt.ttf",  MakeNameCount,       NULL },
    { L"storage.ttf",  MakeStorage,         NULL },
};

/* ---- the packages: a product for each file, so that equal titles do not meet in the registry ---- */

static BOOL RunQueryF(MSIHANDLE hDatabase, LPCWSTR pszFormat, ...)
{
    WCHAR szQuery[1024];
    MSIHANDLE hView;
    va_list args;
    UINT r;

    va_start(args, pszFormat);
    StringCchVPrintfW(szQuery, ARRAYSIZE(szQuery), pszFormat, args);
    va_end(args);
    r = MsiDatabaseOpenViewW(hDatabase, szQuery, &hView);
    if (r == ERROR_SUCCESS)
    {
        r = MsiViewExecute(hView, 0);
        MsiCloseHandle(hView);
    }
    ok(r == ERROR_SUCCESS, "%S failed: %u\n", szQuery, r);
    return r == ERROR_SUCCESS;
}

static BOOL CreatePackage(LPCWSTR pszPath, LPCWSTR pszFile, DWORD cbFile, UINT iFile)
{
    static const struct { LPCWSTR Name; UINT Sequence; } Actions[] =
    {
        { L"CostInitialize", 800 }, { L"FileCost", 900 }, { L"CostFinalize", 1000 }, { L"InstallValidate", 1400 },
        { L"InstallInitialize", 1500 }, { L"ProcessComponents", 1600 }, { L"UnregisterFonts", 2500 }, { L"RemoveFiles", 3500 },
        { L"InstallFiles", 4000 }, { L"RegisterFonts", 5300 }, { L"RegisterProduct", 6100 }, { L"PublishFeatures", 6300 },
        { L"PublishProduct", 6400 }, { L"InstallFinalize", 6600 }
    };
    WCHAR szCode[40];
    MSIHANDLE hDatabase, hSummary;
    UINT r, i;
    BOOL bOk;

    DeleteFileW(pszPath);
    r = MsiOpenDatabaseW(pszPath, (LPCWSTR)MSIDBOPEN_CREATE, &hDatabase);
    ok(r == ERROR_SUCCESS, "MsiOpenDatabaseW failed: %u\n", r);
    if (r != ERROR_SUCCESS)
        return FALSE;

    StringCchPrintfW(g_szProduct, ARRAYSIZE(g_szProduct), L"{2D61F0A8-%04lX-4B3C-%04X-%012lX}", GetCurrentProcessId() & 0xFFFF, 0x9000 + iFile, GetTickCount());
    StringCchPrintfW(g_szComponent, ARRAYSIZE(g_szComponent), L"{74E8B9C2-%04lX-49D7-%04X-%012lX}", GetCurrentProcessId() & 0xFFFF, 0x9000 + iFile, GetTickCount());
    StringCchPrintfW(szCode, ARRAYSIZE(szCode), L"{A1C75E36-%04lX-4E0A-%04X-%012lX}", GetCurrentProcessId() & 0xFFFF, 0x9000 + iFile, GetTickCount());

    bOk = RunQueryF(hDatabase, L"CREATE TABLE `Property` (`Property` CHAR(72) NOT NULL, `Value` CHAR(0) NOT NULL PRIMARY KEY `Property`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductCode', '%s')", g_szProduct) &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductName', 'Font title test')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductVersion', '1.0.0')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ProductLanguage', '1033')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('Manufacturer', 'Test')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Property` (`Property`, `Value`) VALUES ('ALLUSERS', '1')") &&
          RunQueryF(hDatabase, L"CREATE TABLE `Directory` (`Directory` CHAR(72) NOT NULL, `Directory_Parent` CHAR(72), `DefaultDir` CHAR(255) NOT NULL PRIMARY KEY `Directory`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('TARGETDIR', '', 'SourceDir')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('ProgramFilesFolder', 'TARGETDIR', '.')") &&
          RunQueryF(hDatabase, L"INSERT INTO `Directory` (`Directory`, `Directory_Parent`, `DefaultDir`) VALUES ('INSTALLDIR', 'ProgramFilesFolder', 'msifontt:.')") &&
          RunQueryF(hDatabase, L"CREATE TABLE `Component` (`Component` CHAR(72) NOT NULL, `ComponentId` CHAR(38), `Directory_` CHAR(72) NOT NULL, `Attributes` SHORT NOT NULL, `Condition` CHAR(255), `KeyPath` CHAR(72) PRIMARY KEY `Component`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Component` (`Component`, `ComponentId`, `Directory_`, `Attributes`, `KeyPath`) VALUES ('Fonts', '%s', 'INSTALLDIR', %d, '%s')", g_szComponent, TEST_COMPONENT_ATTRIBUTES, pszFile) &&
          RunQueryF(hDatabase, L"CREATE TABLE `Feature` (`Feature` CHAR(38) NOT NULL, `Feature_Parent` CHAR(38), `Title` CHAR(64), `Description` CHAR(255), `Display` SHORT, `Level` SHORT NOT NULL, `Directory_` CHAR(72), `Attributes` SHORT NOT NULL PRIMARY KEY `Feature`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Feature` (`Feature`, `Level`, `Attributes`) VALUES ('Main', 1, 0)") &&
          RunQueryF(hDatabase, L"CREATE TABLE `FeatureComponents` (`Feature_` CHAR(38) NOT NULL, `Component_` CHAR(72) NOT NULL PRIMARY KEY `Feature_`, `Component_`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `FeatureComponents` (`Feature_`, `Component_`) VALUES ('Main', 'Fonts')") &&
          RunQueryF(hDatabase, L"CREATE TABLE `File` (`File` CHAR(72) NOT NULL, `Component_` CHAR(72) NOT NULL, `FileName` CHAR(255) NOT NULL, `FileSize` LONG NOT NULL, `Version` CHAR(72), `Language` CHAR(20), `Attributes` SHORT, `Sequence` SHORT NOT NULL PRIMARY KEY `File`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `File` (`File`, `Component_`, `FileName`, `FileSize`, `Attributes`, `Sequence`) VALUES ('%s', 'Fonts', '%s', %lu, 0, 1)", pszFile, pszFile, cbFile) &&
          RunQueryF(hDatabase, L"CREATE TABLE `Font` (`File_` CHAR(72) NOT NULL, `FontTitle` CHAR(128) PRIMARY KEY `File_`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Font` (`File_`) VALUES ('%s')", pszFile) &&
          RunQueryF(hDatabase, L"CREATE TABLE `Media` (`DiskId` SHORT NOT NULL, `LastSequence` SHORT NOT NULL, `DiskPrompt` CHAR(64), `Cabinet` CHAR(255), `VolumeLabel` CHAR(32), `Source` CHAR(72) PRIMARY KEY `DiskId`)") &&
          RunQueryF(hDatabase, L"INSERT INTO `Media` (`DiskId`, `LastSequence`) VALUES (1, 1)") &&
          RunQueryF(hDatabase, L"CREATE TABLE `InstallExecuteSequence` (`Action` CHAR(72) NOT NULL, `Condition` CHAR(255), `Sequence` SHORT PRIMARY KEY `Action`)");
    for (i = 0; bOk && i < ARRAYSIZE(Actions); i++)
        bOk = RunQueryF(hDatabase, L"INSERT INTO `InstallExecuteSequence` (`Action`, `Sequence`) VALUES ('%s', %u)", Actions[i].Name, Actions[i].Sequence);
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
        MsiSummaryInfoSetPropertyW(hSummary, PID_REVNUMBER, VT_LPSTR, 0, NULL, szCode);
        MsiSummaryInfoSetPropertyW(hSummary, PID_PAGECOUNT, VT_I4, 200, NULL, NULL);
        /* uncompressed source next to the package */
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

/* The name of the value whose data is a file of our directory. Gives the path as well. */
static BOOL FindTitle(LPCWSTR pszKey, LPCWSTR pszFile, LPWSTR pszTitle, DWORD cchTitle, LPWSTR pszPath)
{
    WCHAR szTail[MAX_PATH], szData[MAX_PATH];
    DWORD i, cchName, cbData, dwType;
    BOOL bFound = FALSE;
    LONG lError;
    HKEY hKey;

    pszTitle[0] = UNICODE_NULL;
    StringCchPrintfW(szTail, ARRAYSIZE(szTail), L"\\msifontt\\%s", pszFile);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, pszKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; !bFound; i++)
    {
        cchName = cchTitle;
        cbData = sizeof(szData) - sizeof(WCHAR);
        lError = RegEnumValueW(hKey, i, pszTitle, &cchName, NULL, &dwType, (LPBYTE)szData, &cbData);
        if (lError == ERROR_MORE_DATA)
            continue;
        if (lError != ERROR_SUCCESS)
            break;
        szData[cbData / sizeof(WCHAR)] = UNICODE_NULL;
        if (dwType == REG_SZ && lstrlenW(szData) > lstrlenW(szTail) &&
            !lstrcmpiW(szData + lstrlenW(szData) - lstrlenW(szTail), szTail))
        {
            StringCchCopyW(pszPath, MAX_PATH, szData);
            bFound = TRUE;
        }
    }
    RegCloseKey(hKey);
    if (!bFound)
        pszTitle[0] = UNICODE_NULL;
    return bFound;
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

START_TEST(FontTitle)
{
    static const LPCWSTR Keys[] =
    {
        L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts",
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Fonts"
    };
    static FONTFILE s_File;
    WCHAR szPath[MAX_PATH], szPackage[MAX_PATH], szTitle[1024], szInstalled[MAX_PATH];
    HANDLE hFile;
    DWORD cbWritten;
    BOOL bFound;
    UINT i, k, r;
    HKEY hKey;

    if (!IsElevatedAdministrator())
    {
        skip("needs an elevated administrator\n");
        return;
    }

    GetTempPathW(ARRAYSIZE(g_szDir), g_szDir);
    StringCchCatW(g_szDir, ARRAYSIZE(g_szDir), L"msi_fonttitle");
    CreateDirectoryW(g_szDir, NULL);
    MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);

    StringCchCopyW(g_szMany, ARRAYSIZE(g_szMany), L"Msi Test A");
    while (lstrlenW(g_szMany) + lstrlenW(L" & Msi Test A (TrueType)") <= 512)
        StringCchCatW(g_szMany, ARRAYSIZE(g_szMany), L" & Msi Test A");
    StringCchCatW(g_szMany, ARRAYSIZE(g_szMany), L" (TrueType)");

    for (i = 0; i < ARRAYSIZE(s_Files); i++)
    {
        ZeroMemory(&s_File, sizeof(s_File));
        s_Files[i].Make(&s_File);
        StringCchPrintfW(szPath, ARRAYSIZE(szPath), L"%s\\%s", g_szDir, s_Files[i].File);
        hFile = CreateFileW(szPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW(%S) failed: %lu\n", szPath, GetLastError());
        if (hFile == INVALID_HANDLE_VALUE)
            continue;
        ok(WriteFile(hFile, s_File.Data, s_File.Size, &cbWritten, NULL), "WriteFile failed: %lu\n", GetLastError());
        CloseHandle(hFile);

        StringCchPrintfW(szPackage, ARRAYSIZE(szPackage), L"%s\\fonttitle%u.msi", g_szDir, i);
        if (CreatePackage(szPackage, s_Files[i].File, s_File.Size, i))
        {
            r = MsiInstallProductW(szPackage, L"");
            ok(r == ERROR_SUCCESS, "%S: MsiInstallProductW failed: %u\n", s_Files[i].File, r);

            szInstalled[0] = UNICODE_NULL;
            for (k = 0; k < ARRAYSIZE(Keys); k++)
            {
                bFound = FindTitle(Keys[k], s_Files[i].File, szTitle, ARRAYSIZE(szTitle), szInstalled);
                if (s_Files[i].Title)
                    ok(bFound && !lstrcmpW(szTitle, s_Files[i].Title), "%S, key %u: \"%S\", expected \"%S\"\n",
                       s_Files[i].File, k, bFound ? szTitle : L"no value", s_Files[i].Title);
                else
                    ok(!bFound, "%S, key %u: \"%S\", expected no value\n", s_Files[i].File, k, szTitle);
            }

            if (r == ERROR_SUCCESS)
            {
                /* A font in use is held open for reading: its title is still found, and its value goes */
                hFile = INVALID_HANDLE_VALUE;
                if (szInstalled[0])
                {
                    hFile = CreateFileW(szInstalled, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW(%S) failed: %lu\n", szInstalled, GetLastError());
                }
                r = MsiInstallProductW(szPackage, L"REMOVE=ALL");
                ok(r == ERROR_SUCCESS, "%S: removal failed: %u\n", s_Files[i].File, r);
                if (hFile != INVALID_HANDLE_VALUE)
                    CloseHandle(hFile);

                for (k = 0; k < ARRAYSIZE(Keys); k++)
                {
                    bFound = FindTitle(Keys[k], s_Files[i].File, szTitle, ARRAYSIZE(szTitle), szInstalled);
                    ok(!bFound, "%S, key %u: \"%S\" is left after the removal\n", s_Files[i].File, k, szTitle);
                    if (bFound && RegOpenKeyExW(HKEY_LOCAL_MACHINE, Keys[k], 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
                    {
                        RegDeleteValueW(hKey, szTitle);
                        RegCloseKey(hKey);
                    }
                }
            }
        }
        DeleteFileW(szPackage);
        DeleteFileW(szPath);
    }
    RemoveDirectoryW(g_szDir);
}
