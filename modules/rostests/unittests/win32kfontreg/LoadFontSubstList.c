/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FontSubstitutes key with values that cannot be used: the other substitutes load
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "win32k.h"
#include FT_GLYPH_H
#include "../../../../win32ss/gdi/ntgdi/font.h"

/* The longest name, without its terminator */
#define MAX_NAME 63

UNICODE_STRING g_FontSubstRegPath;

static HANDLE s_hKey;
static LIST_ENTRY s_List;
static WCHAR s_Big[0x8000];
static INT s_iFail = -1; /* this allocation fails, counted from 0 */

PVOID TestAllocate(SIZE_T cb)
{
    return s_iFail-- == 0 ? NULL : malloc(cb);
}

static BOOL CreateKey(PCWSTR pszClass)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Class;
    NTSTATUS Status;

    RtlInitUnicodeString(&Class, pszClass);
    InitializeObjectAttributes(&ObjectAttributes, &g_FontSubstRegPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateKey(&s_hKey, KEY_ALL_ACCESS, &ObjectAttributes, 0,
                         pszClass ? &Class : NULL, REG_OPTION_VOLATILE, NULL);
    ok(NT_SUCCESS(Status), "NtCreateKey failed: 0x%08lx\n", Status);
    return NT_SUCCESS(Status);
}

static VOID DeleteKey(VOID)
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
    InitializeListHead(&s_List);
    return IntLoadFontSubstList(&s_List);
}

static ULONG Count(VOID)
{
    PLIST_ENTRY pEntry;
    ULONG n = 0;

    for (pEntry = s_List.Flink; pEntry != &s_List; pEntry = pEntry->Flink)
        n++;
    return n;
}

static VOID FreeList(VOID)
{
    while (!IsListEmpty(&s_List))
    {
        PFONTSUBST_ENTRY pSubst = CONTAINING_RECORD(RemoveHeadList(&s_List), FONTSUBST_ENTRY, ListEntry);

        RtlFreeUnicodeString(&pSubst->FontNames[FONTSUBST_FROM]);
        RtlFreeUnicodeString(&pSubst->FontNames[FONTSUBST_TO]);
        free(pSubst);
    }
}

static VOID CheckEntry(PCSTR pszWhat, ULONG i, PCWSTR pszFrom, BYTE FromCharSet, PCWSTR pszTo, BYTE ToCharSet)
{
    PLIST_ENTRY pEntry = s_List.Flink;
    PFONTSUBST_ENTRY pSubst;
    PUNICODE_STRING pFrom, pTo;
    ULONG n;

    for (n = 0; n < i && pEntry != &s_List; n++)
        pEntry = pEntry->Flink;
    ok(pEntry != &s_List, "%s: there is no entry %lu\n", pszWhat, i);
    if (pEntry == &s_List)
        return;

    pSubst = CONTAINING_RECORD(pEntry, FONTSUBST_ENTRY, ListEntry);
    pFrom = &pSubst->FontNames[FONTSUBST_FROM];
    pTo = &pSubst->FontNames[FONTSUBST_TO];
    ok(!lstrcmpW(pFrom->Buffer, pszFrom), "%s: entry %lu is from '%ls', expected '%ls'\n",
       pszWhat, i, pFrom->Buffer, pszFrom);
    ok(!lstrcmpW(pTo->Buffer, pszTo), "%s: entry %lu is to '%ls', expected '%ls'\n",
       pszWhat, i, pTo->Buffer, pszTo);
    ok(pFrom->Length == lstrlenW(pszFrom) * sizeof(WCHAR), "%s: length %u\n", pszWhat, pFrom->Length);
    ok(pTo->Length == lstrlenW(pszTo) * sizeof(WCHAR), "%s: length %u\n", pszWhat, pTo->Length);
    ok(pSubst->CharSets[FONTSUBST_FROM] == FromCharSet && pSubst->CharSets[FONTSUBST_TO] == ToCharSet,
       "%s: entry %lu has character sets %u and %u\n", pszWhat, i,
       pSubst->CharSets[FONTSUBST_FROM], pSubst->CharSets[FONTSUBST_TO]);
}

/* One value between two good ones: they load, whatever it is */
static VOID TestBetween(PCSTR pszWhat, PCWSTR pchName, ULONG cchName, ULONG Type,
                        const VOID *Data, ULONG cbData, PCWSTR pszFrom, PCWSTR pszTo)
{
    ULONG n = 0;

    if (!CreateKey(NULL))
        return;
    SetString(L"First", L"First font");
    SetValueN(pchName, cchName, Type, Data, cbData);
    SetString(L"Last", L"Last font");

    ok(Load() == TRUE, "%s: the list did not load\n", pszWhat);
    ok(Count() == (pszFrom ? 3 : 2), "%s: %lu entries\n", pszWhat, Count());
    CheckEntry(pszWhat, n++, L"First", DEFAULT_CHARSET, L"First font", DEFAULT_CHARSET);
    if (pszFrom)
        CheckEntry(pszWhat, n++, pszFrom, DEFAULT_CHARSET, pszTo, DEFAULT_CHARSET);
    CheckEntry(pszWhat, n++, L"Last", DEFAULT_CHARSET, L"Last font", DEFAULT_CHARSET);
    FreeList();
    DeleteKey();
}

static VOID TestSaneKey(VOID)
{
    ULONG i;

    if (!CreateKey(NULL))
        return;
    ok(Load() == TRUE, "An empty key does not load\n");
    ok(Count() == 0, "%lu entries\n", Count());

    SetString(L"Helv", L"MS Sans Serif");
    SetString(L"Arial CE,238", L"Arial,238");
    SetString(L"MS Shell Dlg", L"Microsoft Sans Serif");
    SetString(L"Same", L"SAME");
    SetString(L"Same 2,1", L"Same 2");
    SetString(L"Same 3,204", L"Same 3");
    SetString(L"Times", L"Times New Roman,0");
    ok(Load() == TRUE, "The list did not load\n");
    ok(Count() == 5, "%lu entries\n", Count());
    CheckEntry("Sane", 0, L"Helv", DEFAULT_CHARSET, L"MS Sans Serif", DEFAULT_CHARSET);
    CheckEntry("Sane", 1, L"Arial CE", EASTEUROPE_CHARSET, L"Arial", EASTEUROPE_CHARSET);
    CheckEntry("Sane", 2, L"MS Shell Dlg", DEFAULT_CHARSET, L"Microsoft Sans Serif", DEFAULT_CHARSET);
    CheckEntry("Sane", 3, L"Same 3", RUSSIAN_CHARSET, L"Same 3", DEFAULT_CHARSET);
    CheckEntry("Sane", 4, L"Times", DEFAULT_CHARSET, L"Times New Roman", ANSI_CHARSET);
    FreeList();

    /* Only the entry whose allocation failed is missing */
    for (i = 0; i < 5; i++)
    {
        s_iFail = i;
        ok(Load() == TRUE, "The list did not load\n");
        s_iFail = -1;
        ok(Count() == 4, "%lu entries without allocation %lu\n", Count(), i);
        CheckEntry("Failed allocation", 0, i ? L"Helv" : L"Arial CE", i ? DEFAULT_CHARSET : EASTEUROPE_CHARSET,
                   i ? L"MS Sans Serif" : L"Arial", i ? DEFAULT_CHARSET : EASTEUROPE_CHARSET);
        FreeList();
    }
    DeleteKey();

    /* A key with a class name */
    if (!CreateKey(L"A class name"))
        return;
    SetString(L"Helv", L"MS Sans Serif");
    ok(Load() == TRUE, "The list did not load\n");
    ok(Count() == 1, "%lu entries\n", Count());
    CheckEntry("Class", 0, L"Helv", DEFAULT_CHARSET, L"MS Sans Serif", DEFAULT_CHARSET);
    FreeList();
    DeleteKey();
}

static VOID TestNames(VOID)
{
    static const ULONG Good[] = { 1, 31, 32, 51, 52, 53, 54, 55, 62, MAX_NAME };
    static const ULONG Bad[] = { MAX_NAME + 1, 65, 66, 100, 130, 131, 132, 133, 134, 135, 136, 500, 5000, 16383 };
    CHAR szWhat[40];
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Good); i++)
    {
        FillBig(Good[i]);
        sprintf(szWhat, "Name of %lu", Good[i]);
        TestBetween(szWhat, s_Big, Good[i], REG_SZ, L"x", sizeof(L"x"), s_Big, L"x");
    }
    for (i = 0; i < ARRAYSIZE(Bad); i++)
    {
        FillBig(Bad[i]);
        sprintf(szWhat, "Name of %lu", Bad[i]);
        TestBetween(szWhat, s_Big, Bad[i], REG_SZ, L"x", sizeof(L"x"), NULL, NULL);
    }

    TestBetween("No name", L"", 0, REG_SZ, L"x", sizeof(L"x"), NULL, NULL);
    TestBetween("Only a character set", L",238", 4, REG_SZ, L"x", sizeof(L"x"), NULL, NULL);
    TestBetween("NUL in the name", L"a\0b", 3, REG_SZ, L"x", sizeof(L"x"), NULL, NULL);
    TestBetween("NUL first in the name", L"\0b", 2, REG_SZ, L"x", sizeof(L"x"), NULL, NULL);
}

static VOID TestData(VOID)
{
    static const WCHAR Good[] = L"Arial";
    static const ULONG Lengths[] = { MAX_NAME + 1, 65, 66, 67, 128, 129, 130, 131, 132, 133, 500, 8200, 0x7FFF };
    WCHAR szLong[MAX_NAME + 1];
    CHAR szWhat[40];
    DWORD dwNumber = 0x00410041;
    ULONG i;

    TestBetween("REG_EXPAND_SZ", L"x", 1, REG_EXPAND_SZ, Good, sizeof(Good), L"x", Good);
    TestBetween("REG_NONE", L"x", 1, REG_NONE, Good, sizeof(Good), NULL, NULL);
    TestBetween("REG_BINARY", L"x", 1, REG_BINARY, Good, sizeof(Good), NULL, NULL);
    TestBetween("REG_DWORD", L"x", 1, REG_DWORD, &dwNumber, sizeof(dwNumber), NULL, NULL);
    TestBetween("REG_MULTI_SZ", L"x", 1, REG_MULTI_SZ, Good, sizeof(Good), NULL, NULL);
    TestBetween("Unknown type", L"x", 1, 0x12345678, Good, sizeof(Good), NULL, NULL);

    TestBetween("No data", L"x", 1, REG_SZ, NULL, 0, NULL, NULL);
    TestBetween("One byte", L"x", 1, REG_SZ, Good, 1, NULL, NULL);
    TestBetween("Empty string", L"x", 1, REG_SZ, L"", sizeof(WCHAR), NULL, NULL);
    TestBetween("Only a character set", L"x", 1, REG_SZ, L",238", sizeof(L",238"), NULL, NULL);
    TestBetween("No terminator", L"x", 1, REG_SZ, Good, sizeof(Good) - sizeof(WCHAR), L"x", Good);
    TestBetween("Half a terminator", L"x", 1, REG_SZ, Good, sizeof(Good) - 1, L"x", Good);

    /* The longest name on both sides */
    FillBig(MAX_NAME);
    TestBetween("Longest data", L"x", 1, REG_SZ, s_Big, (MAX_NAME + 1) * sizeof(WCHAR), L"x", s_Big);
    TestBetween("Longest data, no terminator", L"x", 1, REG_SZ, s_Big, MAX_NAME * sizeof(WCHAR), L"x", s_Big);
    lstrcpyW(szLong, s_Big);
    s_Big[0] = L'b';
    TestBetween("Longest name and data", szLong, MAX_NAME, REG_SZ, s_Big, (MAX_NAME + 1) * sizeof(WCHAR),
                szLong, s_Big);

    for (i = 0; i < ARRAYSIZE(Lengths); i++)
    {
        FillBig(Lengths[i]);
        sprintf(szWhat, "Data of %lu", Lengths[i]);
        TestBetween(szWhat, L"x", 1, REG_SZ, s_Big, Lengths[i] * sizeof(WCHAR), NULL, NULL);

        /* A good name with something behind it */
        CopyMemory(s_Big, Good, sizeof(Good));
        sprintf(szWhat, "Name in data of %lu", Lengths[i]);
        TestBetween(szWhat, L"x", 1, REG_SZ, s_Big, Lengths[i] * sizeof(WCHAR), L"x", Good);
    }
}

START_TEST(LoadFontSubstList)
{
    UNICODE_STRING User;
    WCHAR szPath[MAX_PATH];
    NTSTATUS Status;

    Status = RtlFormatCurrentUserKeyPath(&User);
    ok(NT_SUCCESS(Status), "RtlFormatCurrentUserKeyPath failed: 0x%08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    _snwprintf(szPath, ARRAYSIZE(szPath), L"%wZ\\Software\\win32kfontsubst_unittest_%lu",
               &User, GetCurrentProcessId());
    szPath[ARRAYSIZE(szPath) - 1] = UNICODE_NULL;
    RtlFreeUnicodeString(&User);
    RtlInitUnicodeString(&g_FontSubstRegPath, szPath);

    TestSaneKey();
    TestNames();
    TestData();
}
