/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fonts key with values that cannot be used: the other fonts load
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "win32k.h"

#define FONTS_DIR L"\\SystemRoot\\Fonts\\"
#define FULL_PATH (AFRX_ALTERNATIVE_PATH | AFRX_DOS_DEVICE_PATH)
#define MAX_LOADS 16

UNICODE_STRING g_FontRegPath;

static WCHAR s_Loaded[MAX_LOADS][MAX_PATH];
static DWORD s_Flags[MAX_LOADS];
static ULONG s_cLoaded;
static HANDLE s_hKey;
static WCHAR s_Big[0x8000];

INT FASTCALL
IntGdiAddFontResourceEx(
    _In_ PCUNICODE_STRING FileName,
    _In_ DWORD cFiles,
    _In_ DWORD Characteristics,
    _In_ DWORD dwFlags)
{
    ok(cFiles == 1, "cFiles = %lu\n", cFiles);
    ok(Characteristics == 0, "Characteristics = %lx\n", Characteristics);
    ok(FileName->Length < MAX_PATH * sizeof(WCHAR), "Length = %u\n", FileName->Length);
    ok(FileName->Buffer[FileName->Length / sizeof(WCHAR)] == UNICODE_NULL, "Not terminated\n");

    if (s_cLoaded < MAX_LOADS)
    {
        lstrcpynW(s_Loaded[s_cLoaded], FileName->Buffer, MAX_PATH);
        s_Flags[s_cLoaded] = dwFlags;
    }
    s_cLoaded++;

    /* A file that is not there */
    return wcsstr(FileName->Buffer, L"missing") ? 0 : 1;
}

static BOOL CreateFontsKey(PCWSTR pszClass)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Class;
    NTSTATUS Status;

    RtlInitUnicodeString(&Class, pszClass);
    InitializeObjectAttributes(&ObjectAttributes, &g_FontRegPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&s_hKey, KEY_ALL_ACCESS, &ObjectAttributes, 0,
                         pszClass ? &Class : NULL, REG_OPTION_VOLATILE, NULL);
    ok(NT_SUCCESS(Status), "NtCreateKey failed: 0x%08lx\n", Status);
    return NT_SUCCESS(Status);
}

static VOID DeleteFontsKey(VOID)
{
    NTSTATUS Status = NtDeleteKey(s_hKey);

    ok(NT_SUCCESS(Status), "NtDeleteKey failed: 0x%08lx\n", Status);
    NtClose(s_hKey);
}

static VOID SetValueN(PCWSTR pchName, ULONG cchName, ULONG Type, const VOID *Data, ULONG cbData)
{
    UNICODE_STRING Name;
    NTSTATUS Status;

    Name.Buffer = (PWSTR)pchName;
    Name.Length = Name.MaximumLength = (USHORT)(cchName * sizeof(WCHAR));
    Status = NtSetValueKey(s_hKey, &Name, 0, Type, (PVOID)Data, cbData);
    ok(NT_SUCCESS(Status), "NtSetValueKey failed: 0x%08lx\n", Status);
}

static VOID SetString(PCWSTR pszName, PCWSTR pszData)
{
    SetValueN(pszName, lstrlenW(pszName), REG_SZ, pszData, (lstrlenW(pszData) + 1) * sizeof(WCHAR));
}

static VOID FillBig(ULONG cch)
{
    ULONG i;

    for (i = 0; i < cch; i++)
        s_Big[i] = L'a';
    s_Big[cch] = UNICODE_NULL;
}

static BOOL Load(VOID)
{
    s_cLoaded = 0;
    ZeroMemory(s_Loaded, sizeof(s_Loaded));
    return IntLoadFontsInRegistry();
}

static VOID CheckLoaded(PCSTR pszWhat, ULONG i, PCWSTR pszFile, DWORD dwFlags)
{
    ok(i < s_cLoaded && !lstrcmpW(s_Loaded[i], pszFile), "%s: file %lu is '%ls', expected '%ls'\n",
       pszWhat, i, s_Loaded[i], pszFile);
    ok(i < s_cLoaded && s_Flags[i] == dwFlags, "%s: file %lu has flags %lx\n", pszWhat, i, s_Flags[i]);
}

/* One value between two good ones: they load, whatever it is */
static VOID TestBetween(PCSTR pszWhat, PCWSTR pchName, ULONG cchName, ULONG Type,
                        const VOID *Data, ULONG cbData, PCWSTR pszExpected, DWORD dwFlags)
{
    ULONG n = 0;

    if (!CreateFontsKey(NULL))
        return;
    SetString(L"First", L"first.ttf");
    SetValueN(pchName, cchName, Type, Data, cbData);
    SetString(L"Last", L"last.ttf");

    ok(Load() == TRUE, "%s: no font loaded\n", pszWhat);
    ok(s_cLoaded == (pszExpected ? 3 : 2), "%s: %lu files loaded\n", pszWhat, s_cLoaded);
    CheckLoaded(pszWhat, n++, FONTS_DIR L"first.ttf", 0);
    if (pszExpected)
        CheckLoaded(pszWhat, n++, pszExpected, dwFlags);
    CheckLoaded(pszWhat, n++, FONTS_DIR L"last.ttf", 0);
    DeleteFontsKey();
}

static VOID TestSaneKey(VOID)
{
    if (!CreateFontsKey(NULL))
        return;

    ok(Load() == FALSE, "An empty key loads fonts\n");
    ok(s_cLoaded == 0, "%lu files loaded\n", s_cLoaded);

    SetString(L"Only (TrueType)", L"missing.ttf");
    ok(Load() == FALSE, "A missing file loads\n");
    ok(s_cLoaded == 1, "%lu files loaded\n", s_cLoaded);

    SetString(L"One (TrueType)", L"one.ttf");
    SetString(L"Two (TrueType)", L"C:\\Some fonts\\two.ttf");
    SetString(L"One again (TrueType)", L"one.ttf");
    SetString(L"Three & Four (TrueType)", L"sub\\three.ttc");
    ok(Load() == TRUE, "No font loaded\n");
    ok(s_cLoaded == 5, "%lu files loaded\n", s_cLoaded);
    CheckLoaded("Sane", 0, FONTS_DIR L"missing.ttf", 0);
    CheckLoaded("Sane", 1, FONTS_DIR L"one.ttf", 0);
    CheckLoaded("Sane", 2, L"C:\\Some fonts\\two.ttf", FULL_PATH);
    CheckLoaded("Sane", 3, FONTS_DIR L"one.ttf", 0);
    CheckLoaded("Sane", 4, FONTS_DIR L"sub\\three.ttc", 0);
    DeleteFontsKey();

    /* A key with a class name */
    if (!CreateFontsKey(L"A class name"))
        return;
    SetString(L"One (TrueType)", L"one.ttf");
    ok(Load() == TRUE, "No font loaded\n");
    CheckLoaded("Class", 0, FONTS_DIR L"one.ttf", 0);
    DeleteFontsKey();
}

static VOID TestNames(VOID)
{
    static const ULONG Lengths[] = { 255, 256, 498, 499, 500, 1000, 1024, 5000, 16383 };
    CHAR szWhat[40];
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        FillBig(Lengths[i]);
        sprintf(szWhat, "Name of %lu", Lengths[i]);
        TestBetween(szWhat, s_Big, Lengths[i], REG_SZ, L"x.ttf", sizeof(L"x.ttf"), FONTS_DIR L"x.ttf", 0);
    }

    TestBetween("No name", L"", 0, REG_SZ, L"x.ttf", sizeof(L"x.ttf"), FONTS_DIR L"x.ttf", 0);
    TestBetween("NUL in the name", L"a\0b", 3, REG_SZ, L"x.ttf", sizeof(L"x.ttf"), FONTS_DIR L"x.ttf", 0);
    TestBetween("NUL first in the name", L"\0b", 2, REG_SZ, L"x.ttf", sizeof(L"x.ttf"), FONTS_DIR L"x.ttf", 0);
}

static VOID TestData(VOID)
{
    static const WCHAR Good[] = L"x.ttf";
    static const ULONG Lengths[] = { 260, 261, 500, 1000, 1024, 1030, 8000, 8200, 0x7FFF };
    WCHAR szExpected[MAX_PATH];
    CHAR szWhat[40];
    DWORD dwNumber = 0x00410041;
    ULONG i, cchRelative = MAX_PATH - ARRAYSIZE(FONTS_DIR);

    TestBetween("REG_EXPAND_SZ", L"x", 1, REG_EXPAND_SZ, Good, sizeof(Good), FONTS_DIR L"x.ttf", 0);
    TestBetween("REG_NONE", L"x", 1, REG_NONE, Good, sizeof(Good), NULL, 0);
    TestBetween("REG_BINARY", L"x", 1, REG_BINARY, Good, sizeof(Good), NULL, 0);
    TestBetween("REG_DWORD", L"x", 1, REG_DWORD, &dwNumber, sizeof(dwNumber), NULL, 0);
    TestBetween("REG_MULTI_SZ", L"x", 1, REG_MULTI_SZ, Good, sizeof(Good), NULL, 0);
    TestBetween("Unknown type", L"x", 1, 0x12345678, Good, sizeof(Good), NULL, 0);

    TestBetween("No data", L"x", 1, REG_SZ, NULL, 0, NULL, 0);
    TestBetween("One byte", L"x", 1, REG_SZ, Good, 1, NULL, 0);
    TestBetween("Empty string", L"x", 1, REG_SZ, L"", sizeof(WCHAR), NULL, 0);
    TestBetween("No terminator", L"x", 1, REG_SZ, Good, sizeof(Good) - sizeof(WCHAR), FONTS_DIR L"x.ttf", 0);
    TestBetween("Half a terminator", L"x", 1, REG_SZ, Good, sizeof(Good) - 1, FONTS_DIR L"x.ttf", 0);

    /* The longest full path and the longest name in the font directory, and one more character */
    FillBig(MAX_PATH - 1);
    s_Big[0] = L'\\';
    TestBetween("Longest path", L"x", 1, REG_SZ, s_Big, MAX_PATH * sizeof(WCHAR), s_Big, FULL_PATH);
    TestBetween("Longest path, no terminator", L"x", 1, REG_SZ, s_Big, (MAX_PATH - 1) * sizeof(WCHAR),
                s_Big, FULL_PATH);
    FillBig(MAX_PATH);
    s_Big[0] = L'\\';
    TestBetween("Path too long", L"x", 1, REG_SZ, s_Big, (MAX_PATH + 1) * sizeof(WCHAR), NULL, 0);

    FillBig(cchRelative);
    lstrcpyW(szExpected, FONTS_DIR);
    lstrcatW(szExpected, s_Big);
    TestBetween("Longest name", L"x", 1, REG_SZ, s_Big, (cchRelative + 1) * sizeof(WCHAR), szExpected, 0);
    FillBig(cchRelative + 1);
    TestBetween("Name too long", L"x", 1, REG_SZ, s_Big, (cchRelative + 2) * sizeof(WCHAR), NULL, 0);

    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        FillBig(Lengths[i]);
        sprintf(szWhat, "Data of %lu", Lengths[i]);
        TestBetween(szWhat, L"x", 1, REG_SZ, s_Big, Lengths[i] * sizeof(WCHAR), NULL, 0);

        /* A good file name with something behind it */
        CopyMemory(s_Big, Good, sizeof(Good));
        sprintf(szWhat, "Name in data of %lu", Lengths[i]);
        TestBetween(szWhat, L"x", 1, REG_SZ, s_Big, Lengths[i] * sizeof(WCHAR), FONTS_DIR L"x.ttf", 0);
    }
}

START_TEST(LoadFontsInRegistry)
{
    UNICODE_STRING User;
    WCHAR szPath[MAX_PATH];
    NTSTATUS Status;

    Status = RtlFormatCurrentUserKeyPath(&User);
    ok(NT_SUCCESS(Status), "RtlFormatCurrentUserKeyPath failed: 0x%08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    _snwprintf(szPath, ARRAYSIZE(szPath), L"%wZ\\Software\\win32kfontreg_unittest_%lu",
               &User, GetCurrentProcessId());
    szPath[ARRAYSIZE(szPath) - 1] = UNICODE_NULL;
    RtlFreeUnicodeString(&User);
    RtlInitUnicodeString(&g_FontRegPath, szPath);

    TestSaneKey();
    TestNames();
    TestData();
}
