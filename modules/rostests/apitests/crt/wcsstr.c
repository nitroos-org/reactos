/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for wcsstr of the DLLs that export it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

typedef wchar_t *(__cdecl *WCSSTR)(const wchar_t *, const wchar_t *);
typedef char *(__cdecl *STRSTR)(const char *, const char *);

static void TestDll(PCSTR Dll, BOOL EmptyInEmpty)
{
    static const struct
    {
        PCWSTR String, Text;
        PCSTR StringA, TextA;
        int Offset; /* -1: not in the string */
    } Cases[] =
    {
        { L"abc", L"bc", "abc", "bc", 1 },
        { L"abc", L"x", "abc", "x", -1 },
        { L"abc", L"", "abc", "", 0 },
        { L"", L"", "", "", 0 },
        { L"", L"a", "", "a", -1 },
    };
    HMODULE Module = LoadLibraryA(Dll);
    WCSSTR Wide;
    STRSTR Ansi;
    int i;

    if (!Module)
    {
        skip("No %s\n", Dll);
        return;
    }
    Wide = (WCSSTR)GetProcAddress(Module, "wcsstr");
    Ansi = (STRSTR)GetProcAddress(Module, "strstr");
    ok(Wide && Ansi, "%s: wcsstr %p, strstr %p\n", Dll, Wide, Ansi);

    for (i = 0; Wide && Ansi && i < (int)_countof(Cases); i++)
    {
        PCWSTR Expected = Cases[i].Offset < 0 ? NULL : Cases[i].String + Cases[i].Offset;
        PCSTR ExpectedA = Cases[i].Offset < 0 ? NULL : Cases[i].StringA + Cases[i].Offset;
        PCWSTR Result = Wide(Cases[i].String, Cases[i].Text);
        PCSTR ResultA = Ansi(Cases[i].StringA, Cases[i].TextA);

        if (!*Cases[i].String && !*Cases[i].Text && !EmptyInEmpty)
            Expected = NULL;
        ok(Result == Expected, "%s: \"%S\" in \"%S\" (%p): %p\n", Dll, Cases[i].Text, Cases[i].String, Cases[i].String, Result);
        ok(ResultA == ExpectedA, "%s: strstr, \"%s\" in \"%s\" (%p): %p\n", Dll, Cases[i].TextA, Cases[i].StringA, Cases[i].StringA, ResultA);
    }
    FreeLibrary(Module);
}

START_TEST(wcsstr)
{
    TestDll("msvcrt.dll", TRUE);
    TestDll("ntdll.dll", TRUE);
    TestDll("ucrtbase.dll", TRUE);
    TestDll("crtdll.dll", FALSE);
}
