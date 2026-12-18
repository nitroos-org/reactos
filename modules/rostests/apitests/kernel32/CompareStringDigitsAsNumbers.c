/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CompareStringEx / CompareStringW with SORT_DIGITSASNUMBERS (the Python launcher passes
 *              NORM_IGNORECASE | SORT_DIGITSASNUMBERS and printed "Invalid flags" on every run)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every expected value below was MEASURED on Windows 10 (10.0.19045.2006) by an earlier lane and is recorded in the
 * ticket NLS-comparestring-lcid-and-digitsasnumbers-vs-windows (CompareStringEx, en-US; the flags 0x8 and
 * 0x8 | NORM_IGNORECASE gave the same result in every cell). This lane did not run them on Windows. Cells that were
 * not measured (and the cells whose order of arguments or digits the ticket does not give) are NOT here: they are
 * listed in WINDOWS-ROWS-NEEDED-PYRUN1B.md.
 */

#include "precomp.h"

#include <winnls.h>

#ifndef SORT_DIGITSASNUMBERS
#define SORT_DIGITSASNUMBERS 0x00000008
#endif

static const WCHAR ArabicOneTwoThree[] = { 0x0661, 0x0662, 0x0663, 0 };
static const WCHAR ArabicOneZero[] = { 0x0661, 0x0660, 0 };
static const WCHAR AsciiOneArabicTwo[] = { '1', 0x0662, 0 };

static const struct
{
    PCWSTR First;
    PCWSTR Second;
    int WithFlag;       /* CompareStringEx with SORT_DIGITSASNUMBERS: 1 less, 2 equal, 3 greater */
    int WithoutFlag;    /* the same without the flag, 0 when not measured by the ticket */
} Cells[] =
{
    { L"2",      L"10",     CSTR_LESS_THAN,    CSTR_GREATER_THAN },
    { L"007",    L"7",      CSTR_LESS_THAN,    CSTR_LESS_THAN },
    { L"0",      L"00",     CSTR_GREATER_THAN, CSTR_LESS_THAN },
    { L"01",     L"1",      CSTR_LESS_THAN,    CSTR_LESS_THAN },
    { L"a2b",    L"a10b",   CSTR_LESS_THAN,    0 },
    { L"1230",   L"321",    CSTR_GREATER_THAN, CSTR_LESS_THAN },
    { L"12a",    L"12b",    CSTR_LESS_THAN,    0 },
    { L"12a",    L"3a",     CSTR_GREATER_THAN, 0 },
    { L"",       L"1",      CSTR_LESS_THAN,    0 },
    { L"1",      L"a",      CSTR_LESS_THAN,    0 },
    { L"a1",     L"a",      CSTR_GREATER_THAN, 0 },
    { L"1.5",    L"1.10",   CSTR_LESS_THAN,    0 },
    /* 19, 20 digits and more: no loss of precision */
    { L"1234567890123456789",  L"1234567890123456788",  CSTR_GREATER_THAN, 0 },
    { L"1111111111111111111111111111111111111111", L"111111111111111111111111111111111111111", CSTR_GREATER_THAN, 0 },
};

START_TEST(CompareStringDigitsAsNumbers)
{
    static const DWORD Flags[] = { SORT_DIGITSASNUMBERS, SORT_DIGITSASNUMBERS | NORM_IGNORECASE };
    UINT i, f;
    int Result;

    for (i = 0; i < RTL_NUMBER_OF(Cells); i++)
    {
        for (f = 0; f < RTL_NUMBER_OF(Flags); f++)
        {
            SetLastError(0xdeadbeef);
            Result = CompareStringEx(L"en-US", Flags[f], Cells[i].First, -1, Cells[i].Second, -1, NULL, NULL, 0);
            ok(Result == Cells[i].WithFlag, "\"%ls\" against \"%ls\", flags 0x%lx: %d (error %lu), expected %d\n",
               Cells[i].First, Cells[i].Second, Flags[f], Result, GetLastError(), Cells[i].WithFlag);
        }
        if (Cells[i].WithoutFlag)
        {
            Result = CompareStringEx(L"en-US", 0, Cells[i].First, -1, Cells[i].Second, -1, NULL, NULL, 0);
            ok(Result == Cells[i].WithoutFlag, "\"%ls\" against \"%ls\" without the flag: %d, expected %d\n",
               Cells[i].First, Cells[i].Second, Result, Cells[i].WithoutFlag);
        }
    }

    /* digits of another script count by their value, against ASCII digits too */
    Result = CompareStringEx(L"en-US", SORT_DIGITSASNUMBERS, ArabicOneTwoThree, -1, L"123", -1, NULL, NULL, 0);
    ok(Result == CSTR_GREATER_THAN, "Arabic-Indic 123 against 123: %d\n", Result);
    /* the same with NORM_IGNORENONSPACE: equal (measured: "2 only with NORM_IGNORENONSPACE") */
    Result = CompareStringEx(L"en-US", SORT_DIGITSASNUMBERS | NORM_IGNORENONSPACE, ArabicOneTwoThree, -1, L"123", -1,
                             NULL, NULL, 0);
    ok(Result == CSTR_EQUAL, "Arabic-Indic 123 against 123, ignoring nonspacing: %d\n", Result);
    Result = CompareStringEx(L"en-US", SORT_DIGITSASNUMBERS, ArabicOneZero, -1, L"9", -1, NULL, NULL, 0);
    ok(Result == CSTR_GREATER_THAN, "Arabic-Indic 10 against 9: %d\n", Result);
    Result = CompareStringEx(L"en-US", SORT_DIGITSASNUMBERS, AsciiOneArabicTwo, -1, L"12", -1, NULL, NULL, 0);
    ok(Result == CSTR_LESS_THAN, "ASCII 1 and Arabic-Indic 2 against 12: %d\n", Result);

    /* the wide function with an LCID takes the flag (the ticket's probe: result 1 for "2" against "10") */
    SetLastError(0xdeadbeef);
    Result = CompareStringW(LOCALE_USER_DEFAULT, SORT_DIGITSASNUMBERS, L"2", -1, L"10", -1);
    ok(Result == CSTR_LESS_THAN, "CompareStringW with the flag: %d, error %lu\n", Result, GetLastError());

    /*
     * A ReactOS invariant, no Windows value: LOCALE_USE_CP_ACP (0x40000000) only chooses the code page of the ANSI
     * function; on the wide functions it must give the result of the call without it, here for digits of another
     * script (the SORT_DIGITSASNUMBERS comparison once used that bit to switch the digit script off).
     */
    {
        int Plain, WithCp;

        Plain = CompareStringW(LOCALE_USER_DEFAULT, 0, ArabicOneTwoThree, -1, L"123", -1);
        WithCp = CompareStringW(LOCALE_USER_DEFAULT, LOCALE_USE_CP_ACP, ArabicOneTwoThree, -1, L"123", -1);
        ok(WithCp == Plain, "CompareStringW with LOCALE_USE_CP_ACP: %d, without: %d\n", WithCp, Plain);
        Plain = CompareStringEx(L"en-US", 0, ArabicOneTwoThree, -1, L"123", -1, NULL, NULL, 0);
        WithCp = CompareStringEx(L"en-US", LOCALE_USE_CP_ACP, ArabicOneTwoThree, -1, L"123", -1, NULL, NULL, 0);
        ok(WithCp == Plain, "CompareStringEx with LOCALE_USE_CP_ACP: %d, without: %d\n", WithCp, Plain);
        Plain = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, L"123", -1, ArabicOneTwoThree, -1);
        WithCp = CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE | LOCALE_USE_CP_ACP, L"123", -1, ArabicOneTwoThree, -1);
        ok(WithCp == Plain, "reversed, ignoring case: with LOCALE_USE_CP_ACP: %d, without: %d\n", WithCp, Plain);
        Result = CompareStringA(LOCALE_USER_DEFAULT, LOCALE_USE_CP_ACP, "abc", -1, "abc", -1);
        ok(Result == CSTR_EQUAL, "CompareStringA with LOCALE_USE_CP_ACP, equal ASCII strings: %d\n", Result);
        Result = CompareStringA(LOCALE_USER_DEFAULT, LOCALE_USE_CP_ACP, "123", -1, "124", -1);
        ok(Result == CSTR_LESS_THAN, "CompareStringA with LOCALE_USE_CP_ACP, 123 against 124: %d\n", Result);
    }

    /* the Python launcher's call: flags 0x9 */
    Result = CompareStringEx(L"en-US", NORM_IGNORECASE | SORT_DIGITSASNUMBERS, L"PythonCore", -1, L"pythoncore", -1,
                             NULL, NULL, 0);
    ok(Result == CSTR_EQUAL, "PythonCore against pythoncore, flags 0x9: %d\n", Result);

    /* FindNLSStringEx refuses the flag (measured: -1, error 1004) */
    {
        static const WCHAR Source[] = { 'x', 0x0665, 'y', 0 };
        INT Index;

        SetLastError(0xdeadbeef);
        Index = FindNLSStringEx(L"en-US", FIND_FROMSTART | SORT_DIGITSASNUMBERS, Source, -1, L"5", -1, NULL, NULL, NULL, 0);
        ok(Index == -1 && GetLastError() == ERROR_INVALID_FLAGS, "FindNLSStringEx with the flag: %d, error %lu\n",
           Index, GetLastError());

        /* and it does not take LOCALE_USE_CP_ACP either: the script of the digit is not ignored through it */
        Index = FindNLSStringEx(L"en-US", FIND_FROMSTART | LOCALE_USE_CP_ACP, Source, -1, L"5", -1, NULL, NULL, NULL, 0);
        ok(Index == -1, "FindNLSStringEx with LOCALE_USE_CP_ACP finds the ASCII digit in the Arabic-Indic one: %d\n", Index);
    }
}
