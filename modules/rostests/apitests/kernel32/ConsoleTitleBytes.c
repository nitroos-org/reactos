/*
 * PROJECT:     NitroOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetConsoleTitleA with code pages that have characters of more than one byte,
 *              GetConsoleTitleW with buffers that are too small
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static const struct
{
    UINT CodePage;
    PCWSTR Title;
    DWORD Size;
    PCSTR Expected;
} s_Tests[] =
{
    { 1252, L"abc", 64, "abc" },
    { 1252, L"a\x00e9" L"b", 64, "a\xe9" "b" },
    { 1252, L"a\x00e9" L"b", 4, "a\xe9" "b" },
    { CP_UTF8, L"abc", 64, "abc" },
    { CP_UTF8, L"abc", 4, "abc" },
    { CP_UTF8, L"a\x00e9" L"b", 64, "a\xc3\xa9" "b" },
    { CP_UTF8, L"a\x00e9" L"b", 5, "a\xc3\xa9" "b" },
    { CP_UTF8, L"\x3042\x3044", 64, "\xe3\x81\x82\xe3\x81\x84" },
    { CP_UTF8, L"\x3042\x3044", 7, "\xe3\x81\x82\xe3\x81\x84" },
    { CP_UTF8, L"a\xd83d\xde00" L"b", 64, "a\xf0\x9f\x98\x80" "b" },
    { 932, L"\x3042\x3044", 64, "\x82\xa0\x82\xa2" },
    /* No room for a terminator: there is none */
    { 1252, L"abc", 3, "abc" },
    { 1252, L"a\x00e9" L"b", 3, "a\xe9" "b" },
    { CP_UTF8, L"a\x00e9" L"b", 4, "a\xc3\xa9" "b" },
    { CP_UTF8, L"\x3042\x3044", 6, "\xe3\x81\x82\xe3\x81\x84" },
    { CP_UTF8, L"a\xd83d\xde00" L"b", 6, "a\xf0\x9f\x98\x80" "b" },
    { 932, L"\x3042\x3044", 4, "\x82\xa0\x82\xa2" },
    /* No room for the title: an empty text */
    { 1252, L"abc", 2, "" },
    { 1252, L"abc", 1, "" },
    { CP_UTF8, L"abc", 2, "" },
    { CP_UTF8, L"a\x00e9" L"b", 3, "" },
    { CP_UTF8, L"\x3042\x3044", 5, "" },
    { CP_UTF8, L"a\xd83d\xde00" L"b", 5, "" },
    { 932, L"\x3042\x3044", 3, "" },
};

/* The result is the length of the whole title, the buffer has the part that fits in, and a terminator */
static void TestWide(PCWSTR Title, DWORD MaxSize)
{
    DWORD Length = (DWORD)wcslen(Title), Size, Result, Part, i;
    WCHAR Buffer[400];

    ok(SetConsoleTitleW(Title), "SetConsoleTitleW failed with %lu\n", GetLastError());
    for (Size = 0; Size <= MaxSize; Size++)
    {
        for (i = 0; i < _countof(Buffer); i++)
            Buffer[i] = L'#';
        Result = GetConsoleTitleW(Buffer, Size);
        if (Size == 0)
        {
            ok(Result == 0 && Buffer[0] == L'#', "Size 0: returned %lu, %04x\n", Result, Buffer[0]);
            continue;
        }
        Part = min(Length, Size - 1);
        ok(Result == Length, "Length %lu, size %lu: returned %lu\n", Length, Size, Result);
        ok(!wcsncmp(Buffer, Title, Part) && Buffer[Part] == 0, "Length %lu, size %lu: other text, %04x %04x %04x %04x\n",
           Length, Size, Buffer[0], Buffer[1], Buffer[2], Buffer[3]);
        ok(Buffer[Part + 1] == L'#', "Length %lu, size %lu: wrote behind the terminator\n", Length, Size);
    }
}

START_TEST(ConsoleTitleBytes)
{
    WCHAR LongTitle[301];
    CHAR Title[1024];
    DWORD Length, Expected;
    UINT i, j;

    FreeConsole();
    ok(AllocConsole(), "AllocConsole failed with %lu\n", GetLastError());

    for (i = 0; i < _countof(s_Tests); i++)
    {
        if (!SetConsoleCP(s_Tests[i].CodePage))
        {
            skip("%u: no code page %u\n", i, s_Tests[i].CodePage);
            continue;
        }
        ok(SetConsoleTitleW(s_Tests[i].Title), "%u: SetConsoleTitleW failed with %lu\n", i, GetLastError());
        memset(Title, '#', sizeof(Title));
        Length = GetConsoleTitleA(Title, s_Tests[i].Size);
        Expected = (DWORD)strlen(s_Tests[i].Expected);
        ok(Length == Expected, "%u: returned %lu, expected %lu\n", i, Length, Expected);
        ok(!memcmp(Title, s_Tests[i].Expected, Expected) && Title[Expected] == (Expected < s_Tests[i].Size ? 0 : '#'),
           "%u: other text, %02x %02x %02x %02x\n", i,
           (BYTE)Title[0], (BYTE)Title[1], (BYTE)Title[2], (BYTE)Title[3]);
        ok(Title[s_Tests[i].Size] == '#', "%u: wrote behind the buffer\n", i);
    }

    /* An empty title is not written */
    ok(SetConsoleTitleW(L""), "SetConsoleTitleW failed with %lu\n", GetLastError());
    memset(Title, '#', sizeof(Title));
    Length = GetConsoleTitleA(Title, 64);
    ok(Length == 0 && Title[0] == '#', "Empty title: returned %lu, %02x\n", Length, (BYTE)Title[0]);

    TestWide(L"abc", 6);
    TestWide(L"a\x00e9" L"b", 6);

    /* 300 characters of two bytes */
    if (SetConsoleCP(CP_UTF8))
    {
        for (i = 0; i < 300; i++)
            LongTitle[i] = 0xe9;
        LongTitle[i] = 0;
        TestWide(LongTitle, 303);
        for (i = 593; i < 608; i++)
        {
            memset(Title, '#', sizeof(Title));
            Length = GetConsoleTitleA(Title, i);
            Expected = i < 600 ? 0 : 600;
            for (j = 0; j < Expected && (BYTE)Title[j] == (j % 2 ? 0xa9 : 0xc3); j++);
            ok(Length == Expected && j == Expected && Title[i] == '#' && (i == 600 || !Title[j]),
               "size %u: returned %lu, expected %lu, text right up to %u\n", i, Length, Expected, j);
        }
    }
    FreeConsole();
}
