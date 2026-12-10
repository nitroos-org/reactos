/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CompareStringEx: a digit of another script or a full width digit is never equal to the ASCII digit of
 *              the same value, and it still sorts by its value
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10 (10.0.19045) with CompareStringEx for en-US and ar-SA: the digit d of
 * Arabic-Indic, Extended Arabic-Indic, Devanagari and full width digits is greater than the ASCII digit d and less than
 * the ASCII digit d + 1 with every flag below. The exception is the full width digit with NORM_IGNOREWIDTH or
 * LINGUISTIC_IGNORECASE: it is equal to the ASCII digit. SORT_DIGITSASNUMBERS, NORM_IGNORENONSPACE and
 * LINGUISTIC_IGNOREDIACRITIC have no rows here (not taken by this implementation, or not measured).
 */

#include "precomp.h"

#include <winnls.h>

#ifndef LINGUISTIC_IGNORECASE
#define LINGUISTIC_IGNORECASE 0x10
#endif

static const struct
{
    const char *Name;
    WCHAR Zero;
    BOOL FullWidth;
} Scripts[] =
{
    { "Arabic-Indic", 0x0660, FALSE },
    { "Extended Arabic-Indic", 0x06f0, FALSE },
    { "Devanagari", 0x0966, FALSE },
    { "full width", 0xff10, TRUE },
};

static const DWORD Flags[] =
{
    0,
    NORM_IGNORECASE,
    NORM_IGNOREWIDTH,
    SORT_STRINGSORT,
    NORM_IGNORECASE | NORM_IGNOREWIDTH,
    LINGUISTIC_IGNORECASE,
};

static const WCHAR *Locales[] = { L"en-US", L"ar-SA" };

static void
TestScripts(const WCHAR *Locale)
{
    UINT s, f, d;

    for (s = 0; s < RTL_NUMBER_OF(Scripts); s++)
    {
        for (f = 0; f < RTL_NUMBER_OF(Flags); f++)
        {
            DWORD Flag = Flags[f];
            /* The width of a full width digit is ignored by these two flags only */
            BOOL Equal = Scripts[s].FullWidth && (Flag & (NORM_IGNOREWIDTH | LINGUISTIC_IGNORECASE));
            int Expected = Equal ? CSTR_EQUAL : CSTR_GREATER_THAN;

            for (d = 0; d < 10; d++)
            {
                WCHAR Other = Scripts[s].Zero + d, Ascii = L'0' + d, Next = L'0' + d + 1;
                int Result = CompareStringEx(Locale, Flag, &Other, 1, &Ascii, 1, NULL, NULL, 0);

                ok(Result == Expected, "%ls %s digit %u against '%c', flags 0x%lx: %d, expected %d\n",
                   Locale, Scripts[s].Name, d, Ascii, Flag, Result, Expected);
                if (d < 9)
                {
                    Result = CompareStringEx(Locale, Flag, &Other, 1, &Next, 1, NULL, NULL, 0);
                    ok(Result == CSTR_LESS_THAN, "%ls %s digit %u against '%c', flags 0x%lx: %d, expected %d\n",
                       Locale, Scripts[s].Name, d, Next, Flag, Result, CSTR_LESS_THAN);
                }
            }
        }
    }
}

static void
TestStrings(void)
{
    static const WCHAR ArabicOneTwo[] = { 0x0661, 0x0662 }, AsciiOneTwo[] = { '1', '2' };
    static const WCHAR WideFiveA[] = { 0xff15, 'a' }, AsciiFiveA[] = { '5', 'a' };
    static const WCHAR ArabicFiveA[] = { 0x0665, 'a' };
    static const WCHAR ArabicOne[] = { 0x0661 }, ExtendedOne[] = { 0x06f1 };
    int Result;

    Result = CompareStringEx(L"en-US", 0, ArabicOneTwo, 2, AsciiOneTwo, 2, NULL, NULL, 0);
    ok(Result == CSTR_GREATER_THAN, "Arabic-Indic 12 against 12: %d\n", Result);
    Result = CompareStringEx(L"en-US", 0, AsciiFiveA, 2, WideFiveA, 2, NULL, NULL, 0);
    ok(Result == CSTR_LESS_THAN, "5a against full width 5a: %d\n", Result);
    Result = CompareStringEx(L"en-US", 0, ArabicFiveA, 2, AsciiFiveA, 2, NULL, NULL, 0);
    ok(Result == CSTR_GREATER_THAN, "Arabic-Indic 5a against 5a: %d\n", Result);
    Result = CompareStringEx(L"en-US", 0, ArabicOne, 1, ExtendedOne, 1, NULL, NULL, 0);
    ok(Result == CSTR_LESS_THAN, "Arabic-Indic 1 against Extended Arabic-Indic 1: %d\n", Result);
    Result = CompareStringEx(L"en-US", NORM_IGNORECASE, ArabicOne, 1, ExtendedOne, 1, NULL, NULL, 0);
    ok(Result == CSTR_LESS_THAN, "Arabic-Indic 1 against Extended Arabic-Indic 1, ignoring case: %d\n", Result);
}

START_TEST(CompareStringScriptDigits)
{
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Locales); i++)
        TestScripts(Locales[i]);
    TestStrings();
}
