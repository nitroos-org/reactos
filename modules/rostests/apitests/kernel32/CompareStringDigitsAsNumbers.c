/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CompareStringEx / CompareStringW with SORT_DIGITSASNUMBERS, and the comparison of non-ASCII digits
 *              without it (the Python launcher passes NORM_IGNORECASE | SORT_DIGITSASNUMBERS and printed
 *              "Invalid flags" on every run)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every Windows result below was measured on Windows 10 (10.0.19045.2006): CompareStringEx with en-US and with "" gave
 * the same result in every one of these cells. Results: 1 less, 2 equal, 3 greater. A check that states no Windows
 * result says so ("ReactOS only", "unchanged from before").
 * What was not measured is not in this file. SORT_DIGITSASNUMBERS was measured for the ASCII, Arabic-Indic, Extended
 * Arabic-Indic, Devanagari, Bengali, Gurmukhi, Thai, Lao, Tibetan, Myanmar, Khmer, Mongolian and full width digits; the
 * digits of the scripts Gujarati, Oriya, Kannada and Malayalam are text in ReactOS, unmeasured (see digit_value in
 * sortkey.c); the Telugu digits are numbers (the kernel32 winetest locale.c asserts it).
 */

#include "precomp.h"

#include <winnls.h>
#include <versionhelpers.h>

#ifndef SORT_DIGITSASNUMBERS
#define SORT_DIGITSASNUMBERS 0x00000008
#endif

static const WCHAR ArabicOneTwoThree[] = { 0x0661, 0x0662, 0x0663, 0 };

/* Measured on Windows 10: CompareStringEx, en-US and "", result 1 less, 2 equal, 3 greater */
static const struct
{
    PCSTR Id;
    DWORD Flags;
    PCWSTR First;
    PCWSTR Second;
    int Result;
} DigitCells[] =
{

    { "measured on Windows 10", 0x0, L"2", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x00b2", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x00b2", 2 },
    { "measured on Windows 10", 0x4, L"2", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x00b2", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x00b2", 1 },
    { "measured on Windows 10", 0x0, L"2", L"\x2082", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x2082", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x2082", 2 },
    { "measured on Windows 10", 0x4, L"2", L"\x2082", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x2082", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x2082", 1 },
    { "measured on Windows 10", 0x0, L"2", L"\x2461", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x2461", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x2461", 2 },
    { "measured on Windows 10", 0x4, L"2", L"\x2461", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x2461", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x2461", 1 },
    { "measured on Windows 10", 0x0, L"2", L"\xff12", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\xff12", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\xff12", 2 },
    { "measured on Windows 10", 0x4, L"2", L"\xff12", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\xff12", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\xff12", 2 },
    { "measured on Windows 10", 0x0, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x4, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x0662", 1 },
    { "measured on Windows 10", 0x0, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"2", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"2", 2 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\x2082", 3 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\x2082", 3 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\x2082", 2 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\x2082", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\x2082", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\x2082", 3 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\x2461", 3 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\x2461", 2 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\x2461", 2 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\x2461", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\x2461", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\x2461", 3 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\xff12", 2 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\x0662", 1 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b2", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x2082", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x2082", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x2082", L"2", 2 },
    { "measured on Windows 10", 0x4, L"\x2082", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\x00b2", 1 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\x00b2", 2 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\x00b2", 1 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\x00b2", 1 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\x2461", 1 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\x2461", 1 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\x2461", 2 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\x2461", 1 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\x2461", 1 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\x2461", 1 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\xff12", 2 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\x0662", 1 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\x2082", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x2461", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x2461", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x2461", L"2", 2 },
    { "measured on Windows 10", 0x4, L"\x2461", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\x00b2", 2 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\x00b2", 2 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\x00b2", 1 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\x00b2", 1 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\x2082", 3 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\x2082", 3 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\x2082", 2 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\x2082", 3 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\x2082", 3 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\x2082", 3 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\xff12", 2 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\x0662", 1 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\x2461", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\xff12", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\xff12", L"2", 2 },
    { "measured on Windows 10", 0x4, L"\xff12", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"2", 2 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x00b2", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x00b2", 2 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x00b2", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x00b2", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x00b2", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x2082", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x2082", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x2082", 2 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x2082", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x2082", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x2082", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x2461", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x2461", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x2461", 2 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x2461", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x2461", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x2461", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x0662", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\xff12", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x4, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\x00b2", 3 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\x2082", 3 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\x2461", 3 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\x06f2", 1 },
    { "measured on Windows 10", 0x0, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\x0662", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\x00b2", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\x2082", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\x2461", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\x0662", 3 },
    { "measured on Windows 10", 0x0, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x10, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x4, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x1000, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x20000, L"\x06f2", L"\x0968", 1 },
    { "measured on Windows 10", 0x0, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"2", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\x00b2", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\x2082", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\x2461", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\xff12", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\x0662", 3 },
    { "measured on Windows 10", 0x0, L"\x0968", L"\x06f2", 3 },
    { "measured on Windows 10", 0x1, L"\x0968", L"\x06f2", 3 },
    { "measured on Windows 10", 0x10, L"\x0968", L"\x06f2", 3 },
    { "measured on Windows 10", 0x4, L"\x0968", L"\x06f2", 3 },
    { "measured on Windows 10", 0x1000, L"\x0968", L"\x06f2", 3 },
    { "measured on Windows 10", 0x20000, L"\x0968", L"\x06f2", 3 },

    { "measured on Windows 10", 0x0, L"1", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x00b9", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x00b9", 2 },
    { "measured on Windows 10", 0x4, L"1", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x00b9", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x00b9", 1 },
    { "measured on Windows 10", 0x0, L"1", L"\x2081", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x2081", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x2081", 2 },
    { "measured on Windows 10", 0x4, L"1", L"\x2081", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x2081", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x2081", 1 },
    { "measured on Windows 10", 0x0, L"1", L"\x2460", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x2460", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x2460", 2 },
    { "measured on Windows 10", 0x4, L"1", L"\x2460", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x2460", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x2460", 1 },
    { "measured on Windows 10", 0x0, L"1", L"\xff11", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\xff11", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\xff11", 2 },
    { "measured on Windows 10", 0x4, L"1", L"\xff11", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\xff11", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\xff11", 2 },
    { "measured on Windows 10", 0x0, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x4, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x0661", 1 },
    { "measured on Windows 10", 0x0, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"1", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"1", 2 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\x2081", 3 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\x2081", 3 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\x2081", 2 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\x2081", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\x2081", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\x2081", 3 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\x2460", 3 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\x2460", 2 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\x2460", 2 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\x2460", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\x2460", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\x2460", 3 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\xff11", 2 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\x0661", 1 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\x00b9", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x2081", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x2081", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x2081", L"1", 2 },
    { "measured on Windows 10", 0x4, L"\x2081", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\x00b9", 1 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\x00b9", 2 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\x00b9", 1 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\x00b9", 1 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\x2460", 1 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\x2460", 1 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\x2460", 2 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\x2460", 1 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\x2460", 1 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\x2460", 1 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\xff11", 2 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\x0661", 1 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\x2081", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x2460", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x2460", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x2460", L"1", 2 },
    { "measured on Windows 10", 0x4, L"\x2460", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\x00b9", 2 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\x00b9", 2 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\x00b9", 1 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\x00b9", 1 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\x2081", 3 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\x2081", 3 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\x2081", 2 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\x2081", 3 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\x2081", 3 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\x2081", 3 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\xff11", 2 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\x0661", 1 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\x2460", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\xff11", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\xff11", L"1", 2 },
    { "measured on Windows 10", 0x4, L"\xff11", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"1", 2 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x00b9", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x00b9", 2 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x00b9", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x00b9", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x00b9", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x2081", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x2081", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x2081", 2 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x2081", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x2081", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x2081", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x2460", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x2460", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x2460", 2 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x2460", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x2460", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x2460", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x0661", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x4, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\x00b9", 3 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\x2081", 3 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\x2460", 3 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\x06f1", 1 },
    { "measured on Windows 10", 0x0, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\x0661", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\x00b9", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\x2081", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\x2460", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\x0661", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x1, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x10, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x4, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x1000, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x20000, L"\x06f1", L"\x0967", 1 },
    { "measured on Windows 10", 0x0, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"1", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\x00b9", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\x2081", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\x2460", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\xff11", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\x0661", 3 },
    { "measured on Windows 10", 0x0, L"\x0967", L"\x06f1", 3 },
    { "measured on Windows 10", 0x1, L"\x0967", L"\x06f1", 3 },
    { "measured on Windows 10", 0x10, L"\x0967", L"\x06f1", 3 },
    { "measured on Windows 10", 0x4, L"\x0967", L"\x06f1", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967", L"\x06f1", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967", L"\x06f1", 3 },

    { "measured on Windows 10", 0x0, L"123", L"\xff11\xff12\xff13", 1 },
    { "measured on Windows 10", 0x1, L"123", L"\xff11\xff12\xff13", 1 },
    { "measured on Windows 10", 0x10, L"123", L"\xff11\xff12\xff13", 2 },
    { "measured on Windows 10", 0x4, L"123", L"\xff11\xff12\xff13", 1 },
    { "measured on Windows 10", 0x1000, L"123", L"\xff11\xff12\xff13", 1 },
    { "measured on Windows 10", 0x20000, L"123", L"\xff11\xff12\xff13", 2 },
    { "measured on Windows 10", 0x0, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x1, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x10, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x4, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x1000, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x20000, L"123", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x0, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x10, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x4, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1000, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x20000, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x0, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x10, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x4, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1000, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x20000, L"123", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x0, L"\xff11\xff12\xff13", L"123", 3 },
    { "measured on Windows 10", 0x1, L"\xff11\xff12\xff13", L"123", 3 },
    { "measured on Windows 10", 0x10, L"\xff11\xff12\xff13", L"123", 2 },
    { "measured on Windows 10", 0x4, L"\xff11\xff12\xff13", L"123", 3 },
    { "measured on Windows 10", 0x1000, L"\xff11\xff12\xff13", L"123", 3 },
    { "measured on Windows 10", 0x20000, L"\xff11\xff12\xff13", L"123", 2 },
    { "measured on Windows 10", 0x0, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x1, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x10, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x4, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { "measured on Windows 10", 0x0, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x10, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x4, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11\xff12\xff13", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x0, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x10, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x4, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1000, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x20000, L"\xff11\xff12\xff13", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x0, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x1, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x10, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x4, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661\x0662\x0663", L"123", 3 },
    { "measured on Windows 10", 0x0, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x10, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x4, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1000, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x20000, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x0, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x10, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x4, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x1000, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x20000, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { "measured on Windows 10", 0x0, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x10, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x4, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1000, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x20000, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x0, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1\x06f2\x06f3", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x1, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x10, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x4, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x1000, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x20000, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x0, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x10, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x4, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x1000, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x20000, L"\x06f1\x06f2\x06f3", L"\x0967\x0968\x0969", 1 },
    { "measured on Windows 10", 0x0, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x1, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x10, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x4, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967\x0968\x0969", L"123", 3 },
    { "measured on Windows 10", 0x0, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x10, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x4, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967\x0968\x0969", L"\xff11\xff12\xff13", 3 },
    { "measured on Windows 10", 0x0, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x1, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x10, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x4, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { "measured on Windows 10", 0x0, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },
    { "measured on Windows 10", 0x1, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },
    { "measured on Windows 10", 0x10, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },
    { "measured on Windows 10", 0x4, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },
    { "measured on Windows 10", 0x1000, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },
    { "measured on Windows 10", 0x20000, L"\x0967\x0968\x0969", L"\x06f1\x06f2\x06f3", 3 },

    { "measured on Windows 10", 0x0, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x1, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x10, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x4, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x1000, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x20000, L"a\x0662", L"A2", 3 },
    { "measured on Windows 10", 0x0, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x1, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x10, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x4, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"A2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x0, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x1, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x10, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x4, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x1000, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x20000, L"a\x0662", L"a2", 3 },
    { "measured on Windows 10", 0x0, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x1, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x10, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x4, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"a2", L"a\x0662", 1 },
    { "measured on Windows 10", 0x0, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x1, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x10, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x4, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x1000, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x20000, L"file\x0662", L"FILE2", 3 },
    { "measured on Windows 10", 0x0, L"FILE2", L"file\x0662", 1 },
    { "measured on Windows 10", 0x1, L"FILE2", L"file\x0662", 1 },
    { "measured on Windows 10", 0x10, L"FILE2", L"file\x0662", 1 },
    { "measured on Windows 10", 0x4, L"FILE2", L"file\x0662", 1 },
    { "measured on Windows 10", 0x1000, L"FILE2", L"file\x0662", 1 },
    { "measured on Windows 10", 0x20000, L"FILE2", L"file\x0662", 1 },

    { "measured on Windows 10", 0x2, L"a\x0662", L"a2", 2 },
    { "measured on Windows 10", 0x20, L"a\x0662", L"a2", 2 },
    { "measured on Windows 10", 0x2, L"\x0662", L"2", 2 },
    { "measured on Windows 10", 0x20, L"\x0662", L"2", 2 },

    { "measured on Windows 10", 0x8, L"2", L"10", 1 },
    { "measured on Windows 10", 0x8, L"10", L"2", 3 },
    { "measured on Windows 10", 0x8, L"a2b", L"a10b", 1 },
    { "measured on Windows 10", 0x8, L"a10b", L"a2b", 3 },
    { "measured on Windows 10", 0x8, L"1230", L"321", 3 },
    { "measured on Windows 10", 0x8, L"321", L"1230", 1 },
    { "measured on Windows 10", 0x8, L"12a", L"12b", 1 },
    { "measured on Windows 10", 0x8, L"12b", L"12a", 3 },
    { "measured on Windows 10", 0x8, L"12a", L"3a", 3 },
    { "measured on Windows 10", 0x8, L"3a", L"12a", 1 },
    { "measured on Windows 10", 0x8, L"a1", L"a", 3 },
    { "measured on Windows 10", 0x8, L"a", L"a1", 1 },
    { "measured on Windows 10", 0x8, L"1234567890123456789", L"1234567890123456788", 3 },
    { "measured on Windows 10", 0x8, L"1234567890123456788", L"1234567890123456789", 1 },
    { "measured on Windows 10", 0x8, L"1234567890123456789012345678901234567890", L"123456789012345678901234567890123456789", 3 },
    { "measured on Windows 10", 0x8, L"123456789012345678901234567890123456789", L"1234567890123456789012345678901234567890", 1 },
    { "measured on Windows 10", 0x8, L"1234567891234567891234567891234567891234", L"123456789123456789123456789123456789123", 3 },
    { "measured on Windows 10", 0x8, L"123456789123456789123456789123456789123", L"1234567891234567891234567891234567891234", 1 },
    { "measured on Windows 10", 0x8, L"007", L"7", 1 },
    { "measured on Windows 10", 0x8, L"7", L"007", 3 },
    { "measured on Windows 10", 0x8, L"0", L"00", 3 },
    { "measured on Windows 10", 0x8, L"00", L"0", 1 },
    { "measured on Windows 10", 0x8, L"01", L"1", 1 },
    { "measured on Windows 10", 0x8, L"1", L"01", 3 },
    { "measured on Windows 10", 0x8, L"", L"1", 1 },
    { "measured on Windows 10", 0x8, L"1", L"", 3 },
    { "measured on Windows 10", 0x8, L"1", L"a", 1 },
    { "measured on Windows 10", 0x8, L"a", L"1", 3 },
    { "measured on Windows 10", 0x8, L"1.5", L"1.10", 1 },
    { "measured on Windows 10", 0x8, L"1.10", L"1.5", 3 },
    { "measured on Windows 10", 0x9, L"2", L"10", 1 },
    { "measured on Windows 10", 0x9, L"10", L"2", 3 },
    { "measured on Windows 10", 0x9, L"a2b", L"a10b", 1 },
    { "measured on Windows 10", 0x9, L"a10b", L"a2b", 3 },
    { "measured on Windows 10", 0x9, L"1230", L"321", 3 },
    { "measured on Windows 10", 0x9, L"321", L"1230", 1 },
    { "measured on Windows 10", 0x9, L"12a", L"12b", 1 },
    { "measured on Windows 10", 0x9, L"12b", L"12a", 3 },
    { "measured on Windows 10", 0x9, L"12a", L"3a", 3 },
    { "measured on Windows 10", 0x9, L"3a", L"12a", 1 },
    { "measured on Windows 10", 0x9, L"a1", L"a", 3 },
    { "measured on Windows 10", 0x9, L"a", L"a1", 1 },
    { "measured on Windows 10", 0x9, L"1234567890123456789", L"1234567890123456788", 3 },
    { "measured on Windows 10", 0x9, L"1234567890123456788", L"1234567890123456789", 1 },
    { "measured on Windows 10", 0x9, L"1234567890123456789012345678901234567890", L"123456789012345678901234567890123456789", 3 },
    { "measured on Windows 10", 0x9, L"123456789012345678901234567890123456789", L"1234567890123456789012345678901234567890", 1 },
    { "measured on Windows 10", 0x9, L"1234567891234567891234567891234567891234", L"123456789123456789123456789123456789123", 3 },
    { "measured on Windows 10", 0x9, L"123456789123456789123456789123456789123", L"1234567891234567891234567891234567891234", 1 },
    { "measured on Windows 10", 0x9, L"007", L"7", 1 },
    { "measured on Windows 10", 0x9, L"7", L"007", 3 },
    { "measured on Windows 10", 0x9, L"0", L"00", 3 },
    { "measured on Windows 10", 0x9, L"00", L"0", 1 },
    { "measured on Windows 10", 0x9, L"01", L"1", 1 },
    { "measured on Windows 10", 0x9, L"1", L"01", 3 },
    { "measured on Windows 10", 0x9, L"", L"1", 1 },
    { "measured on Windows 10", 0x9, L"1", L"", 3 },
    { "measured on Windows 10", 0x9, L"1", L"a", 1 },
    { "measured on Windows 10", 0x9, L"a", L"1", 3 },
    { "measured on Windows 10", 0x9, L"1.5", L"1.10", 1 },
    { "measured on Windows 10", 0x9, L"1.10", L"1.5", 3 },

    { "measured on Windows 10", 0x0, L"2", L"10", 3 },
    { "measured on Windows 10", 0x0, L"10", L"2", 1 },
    { "measured on Windows 10", 0x0, L"007", L"7", 1 },
    { "measured on Windows 10", 0x0, L"7", L"007", 3 },
    { "measured on Windows 10", 0x0, L"0", L"00", 1 },
    { "measured on Windows 10", 0x0, L"00", L"0", 3 },
    { "measured on Windows 10", 0x0, L"01", L"1", 1 },
    { "measured on Windows 10", 0x0, L"1", L"01", 3 },
    { "measured on Windows 10", 0x0, L"1230", L"321", 1 },
    { "measured on Windows 10", 0x0, L"321", L"1230", 3 },

    { "measured on Windows 10", 0x8, L"\x0661\x0660", L"9", 3 },
    { "measured on Windows 10", 0x8, L"9", L"\x0661\x0660", 1 },
    { "measured on Windows 10", 0x8, L"1\x0662", L"12", 1 },
    { "measured on Windows 10", 0x8, L"12", L"1\x0662", 3 },

    { "measured on Windows 10", 0x9, L"PythonCore", L"pythoncore", 2 },
    { "measured on Windows 10", 0x9, L"pythoncore", L"PythonCore", 2 },
};


static const struct
{
    PCSTR Id;
    DWORD Flags;
    PCWSTR Source;
    PCWSTR Value;
    INT Index;
    INT Length;
    DWORD Error;    /* 0: the call set none */
} DigitFinds[] =
{
    { "Ad", 0x2,  L"a\x0662",    L"2",      1,  1, 0 },
    { "Ad", 0x2,  L"file\x0662", L"2",      4,  1, 0 },
    { "Ad", 0x0,  L"a\x0662",    L"2",     -1,  0, 0 },
    { "Ad", 0x0,  L"file\x0662", L"2",     -1,  0, 0 },
    { "Ad", 0x2,  L"a2",          L"\x0662", 1,  1, 0 },
    { "Ad", 0x20, L"a\x0662",    L"2",      1,  1, 0 },
    { "Ad", 0x2,  L"a2",          L"2",      1,  1, 0 },
    { "Ad", 0x1,  L"a\x00b2",    L"2",     -1,  0, 0 },
    { "measured on Windows 10", 0x8, L"x\x0665y",  L"5",     -1,  0, ERROR_INVALID_FLAGS },
    { "measured on Windows 10", 0x0, L"x\x0665y",  L"5",     -1,  0, 0 },
};


/*
 * Every cell below was measured on Windows 10 19045: CompareStringEx with en-US and with "" gave the same result in
 * every cell. Result: 1 less, 2 equal, 3 greater.
 */
static const struct
{
    DWORD Flags;
    PCWSTR First;
    PCWSTR Second;
    int Result;
} MeasuredCells[] =
{
    { 0x8, L"a1", L"a01", 3 },
    { 0x9, L"a1", L"a01", 3 },
    { 0x8, L"a01", L"a1", 1 },
    { 0x9, L"a01", L"a1", 1 },
    { 0x8, L"a01", L"a001", 3 },
    { 0x9, L"a01", L"a001", 3 },
    { 0x8, L"a001", L"a01", 1 },
    { 0x9, L"a001", L"a01", 1 },
    { 0x8, L"a1", L"a001", 3 },
    { 0x9, L"a1", L"a001", 3 },
    { 0x8, L"a001", L"a1", 1 },
    { 0x9, L"a001", L"a1", 1 },
    { 0x8, L"01", L"1", 1 },
    { 0x9, L"01", L"1", 1 },
    { 0x8, L"1", L"01", 3 },
    { 0x9, L"1", L"01", 3 },
    { 0x8, L"001", L"01", 1 },
    { 0x9, L"001", L"01", 1 },
    { 0x8, L"01", L"001", 3 },
    { 0x9, L"01", L"001", 3 },
    { 0x8, L"a2", L"a10", 1 },
    { 0x9, L"a2", L"a10", 1 },
    { 0x8, L"a10", L"a2", 3 },
    { 0x9, L"a10", L"a2", 3 },
    { 0x8, L"a1b", L"ab", 1 },
    { 0x9, L"a1b", L"ab", 1 },
    { 0x8, L"ab", L"a1b", 3 },
    { 0x9, L"ab", L"a1b", 3 },
    { 0x8, L"a2b", L"a2c", 1 },
    { 0x9, L"a2b", L"a2c", 1 },
    { 0x8, L"a2c", L"a2b", 3 },
    { 0x9, L"a2c", L"a2b", 3 },
    { 0x8, L"a2", L"a2b", 1 },
    { 0x9, L"a2", L"a2b", 1 },
    { 0x8, L"a2b", L"a2", 3 },
    { 0x9, L"a2b", L"a2", 3 },
    { 0x8, L"1", L"a", 1 },
    { 0x9, L"1", L"a", 1 },
    { 0x8, L"a", L"1", 3 },
    { 0x9, L"a", L"1", 3 },
    { 0x8, L"1", L" ", 3 },
    { 0x9, L"1", L" ", 3 },
    { 0x8, L" ", L"1", 1 },
    { 0x9, L" ", L"1", 1 },
    { 0x8, L"12", L"123", 1 },
    { 0x9, L"12", L"123", 1 },
    { 0x8, L"123", L"12", 3 },
    { 0x9, L"123", L"12", 3 },
    { 0x8, L"", L"1", 1 },
    { 0x9, L"", L"1", 1 },
    { 0x8, L"1", L"", 3 },
    { 0x9, L"1", L"", 3 },
    { 0x8, L"", L"", 2 },
    { 0x9, L"", L"", 2 },
    { 0x8, L"x12", L"x12", 2 },
    { 0x9, L"x12", L"x12", 2 },
    { 0x8, L"A1", L"a2", 1 },
    { 0x9, L"A1", L"a2", 1 },
    { 0x8, L"a2", L"A1", 3 },
    { 0x9, L"a2", L"A1", 3 },
    { 0x8, L"a1b", L"A1c", 1 },
    { 0x9, L"a1b", L"A1c", 1 },
    { 0x8, L"A1c", L"a1b", 3 },
    { 0x9, L"A1c", L"a1b", 3 },
    { 0x8, L"\x00e9" L"1b", L"e1c", 1 },
    { 0x9, L"\x00e9" L"1b", L"e1c", 1 },
    { 0x8, L"e1c", L"\x00e9" L"1b", 3 },
    { 0x9, L"e1c", L"\x00e9" L"1b", 3 },
    { 0x8, L"e1b", L"\x00e9" L"1c", 1 },
    { 0x9, L"e1b", L"\x00e9" L"1c", 1 },
    { 0x8, L"\x00e9" L"1c", L"e1b", 3 },
    { 0x9, L"\x00e9" L"1c", L"e1b", 3 },
    { 0x8, L"01a", L"1A", 1 },
    { 0x9, L"01a", L"1A", 1 },
    { 0x8, L"1A", L"01a", 3 },
    { 0x9, L"1A", L"01a", 3 },
    { 0x8, L"01A", L"1a", 1 },
    { 0x9, L"01A", L"1a", 1 },
    { 0x8, L"1a", L"01A", 3 },
    { 0x9, L"1a", L"01A", 3 },
    { 0x8, L"00a1", L"0a1", 1 },
    { 0x9, L"00a1", L"0a1", 1 },
    { 0x8, L"0a1", L"00a1", 3 },
    { 0x9, L"0a1", L"00a1", 3 },
    { 0x8, L"1.01", L"1.1", 1 },
    { 0x9, L"1.01", L"1.1", 1 },
    { 0x8, L"1.1", L"1.01", 3 },
    { 0x9, L"1.1", L"1.01", 3 },
    { 0x8, L"0", L"000", 3 },
    { 0x9, L"0", L"000", 3 },
    { 0x8, L"000", L"0", 1 },
    { 0x9, L"000", L"0", 1 },
    { 0x8, L"00", L"000", 3 },
    { 0x9, L"00", L"000", 3 },
    { 0x8, L"000", L"00", 1 },
    { 0x9, L"000", L"00", 1 },
    { 0x8, L"0", L"00", 3 },
    { 0x9, L"0", L"00", 3 },
    { 0x8, L"00", L"0", 1 },
    { 0x9, L"00", L"0", 1 },
    { 0x8, L"007", L"7", 1 },
    { 0x9, L"007", L"7", 1 },
    { 0x8, L"7", L"007", 3 },
    { 0x9, L"7", L"007", 3 },
    { 0x8, L"\x0661\x0662" L"3", L"123", 1 },
    { 0x9, L"\x0661\x0662" L"3", L"123", 1 },
    { 0x8, L"123", L"\x0661\x0662" L"3", 3 },
    { 0x9, L"123", L"\x0661\x0662" L"3", 3 },
    { 0x8, L"1\x0662" L"3", L"123", 1 },
    { 0x9, L"1\x0662" L"3", L"123", 1 },
    { 0x8, L"123", L"1\x0662" L"3", 3 },
    { 0x9, L"123", L"1\x0662" L"3", 3 },
    { 0x8, L"1\x0662", L"12", 1 },
    { 0x9, L"1\x0662", L"12", 1 },
    { 0x8, L"12", L"1\x0662", 3 },
    { 0x9, L"12", L"1\x0662", 3 },
    { 0x8, L"\x0661\x0662", L"12", 3 },
    { 0x9, L"\x0661\x0662", L"12", 3 },
    { 0x8, L"12", L"\x0661\x0662", 1 },
    { 0x9, L"12", L"\x0661\x0662", 1 },
    { 0x8, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { 0x9, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { 0x8, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { 0x9, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { 0x8, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { 0x9, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { 0x8, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { 0x9, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { 0x8, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { 0x9, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { 0x8, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { 0x9, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { 0x8, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x9, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x8, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x9, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x8, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x9, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x8, L"123", L"\x0967\x0968\x0969", 1 },
    { 0x9, L"123", L"\x0967\x0968\x0969", 1 },
    { 0x8, L"\xff11\xff12\xff13", L"123", 3 },
    { 0x9, L"\xff11\xff12\xff13", L"123", 3 },
    { 0x8, L"123", L"\xff11\xff12\xff13", 1 },
    { 0x9, L"123", L"\xff11\xff12\xff13", 1 },
    { 0x8, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x9, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x8, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0x9, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0x20008, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { 0x20009, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 1 },
    { 0x20008, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { 0x20009, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 3 },
    { 0x20008, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { 0x20009, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 1 },
    { 0x20008, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { 0x20009, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 3 },
    { 0x20008, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { 0x20009, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 3 },
    { 0x20008, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { 0x20009, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 1 },
    { 0x20008, L"\xff11\xff12\xff13", L"123", 2 },
    { 0x20009, L"\xff11\xff12\xff13", L"123", 2 },
    { 0x20008, L"123", L"\xff11\xff12\xff13", 2 },
    { 0x20009, L"123", L"\xff11\xff12\xff13", 2 },
    { 0xa, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 2 },
    { 0xb, L"\x0661\x0662\x0663", L"\x06f1\x06f2\x06f3", 2 },
    { 0xa, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 2 },
    { 0xb, L"\x06f1\x06f2\x06f3", L"\x0661\x0662\x0663", 2 },
    { 0xa, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 2 },
    { 0xb, L"\x0661\x0662\x0663", L"\x0967\x0968\x0969", 2 },
    { 0xa, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 2 },
    { 0xb, L"\x0967\x0968\x0969", L"\x0661\x0662\x0663", 2 },
    { 0xa, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 1 },
    { 0xb, L"\x0661\x0662\x0663", L"\xff11\xff12\xff13", 1 },
    { 0xa, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 3 },
    { 0xb, L"\xff11\xff12\xff13", L"\x0661\x0662\x0663", 3 },
    { 0xa, L"\x0661\x0662\x0663", L"123", 2 },
    { 0xb, L"\x0661\x0662\x0663", L"123", 2 },
    { 0xa, L"123", L"\x0661\x0662\x0663", 2 },
    { 0xb, L"123", L"\x0661\x0662\x0663", 2 },
    { 0x8, L"\x0661", L"2", 1 },
    { 0x8, L"\x0661", L"10", 1 },
    { 0x8, L"\xff11", L"2", 1 },
    { 0x20008, L"\xff11", L"1", 2 },
    { 0x8, L"\x00b9", L"1", 3 },
    { 0x9, L"\x00b9", L"1", 3 },
    { 0x8, L"1", L"\x00b9", 1 },
    { 0x9, L"1", L"\x00b9", 1 },
    { 0x8, L"\x00b2", L"2", 3 },
    { 0x9, L"\x00b2", L"2", 3 },
    { 0x8, L"2", L"\x00b2", 1 },
    { 0x9, L"2", L"\x00b2", 1 },
    { 0x8, L"\x2082", L"2", 3 },
    { 0x9, L"\x2082", L"2", 3 },
    { 0x8, L"2", L"\x2082", 1 },
    { 0x9, L"2", L"\x2082", 1 },
    { 0x8, L"\x2460", L"1", 3 },
    { 0x9, L"\x2460", L"1", 3 },
    { 0x8, L"1", L"\x2460", 1 },
    { 0x9, L"1", L"\x2460", 1 },
    { 0x1, L"\x00b9", L"1", 3 },
    { 0x1, L"1", L"\x00b9", 1 },
    { 0x1, L"\x2460", L"1", 3 },
    { 0x1, L"1", L"\x2460", 1 },
    { 0xc, L"1-2", L"12", 1 },
    { 0xd, L"1-2", L"12", 1 },
    { 0xc, L"12", L"1-2", 3 },
    { 0xd, L"12", L"1-2", 3 },
    { 0x8, L"1-2", L"12", 1 },
    { 0x9, L"1-2", L"12", 1 },
    { 0x8, L"12", L"1-2", 3 },
    { 0x9, L"12", L"1-2", 3 },
    { 0x8, L"1,5", L"1,10", 1 },
    { 0x9, L"1,5", L"1,10", 1 },
    { 0x8, L"1,10", L"1,5", 3 },
    { 0x9, L"1,10", L"1,5", 3 },
    { 0x8, L"1-5", L"1-10", 1 },
    { 0x9, L"1-5", L"1-10", 1 },
    { 0x8, L"1-10", L"1-5", 3 },
    { 0x9, L"1-10", L"1-5", 3 },
    { 0x8, L"1 5", L"1 10", 1 },
    { 0x9, L"1 5", L"1 10", 1 },
    { 0x8, L"1 10", L"1 5", 3 },
    { 0x9, L"1 10", L"1 5", 3 },
    { 0x8, L"1_5", L"1_10", 1 },
    { 0x9, L"1_5", L"1_10", 1 },
    { 0x8, L"1_10", L"1_5", 3 },
    { 0x9, L"1_10", L"1_5", 3 },
    { 0x8, L"1.5", L"1.10", 1 },
    { 0x9, L"1.5", L"1.10", 1 },
    { 0x8, L"1.10", L"1.5", 3 },
    { 0x9, L"1.10", L"1.5", 3 },
    { 0x8, L"1111111111111111111", L"1111111111111111112", 1 },
    { 0x9, L"1111111111111111111", L"1111111111111111112", 1 },
    { 0x8, L"1111111111111111112", L"1111111111111111111", 3 },
    { 0x9, L"1111111111111111112", L"1111111111111111111", 3 },
    { 0x8, L"11111111111111111111", L"11111111111111111112", 1 },
    { 0x9, L"11111111111111111111", L"11111111111111111112", 1 },
    { 0x8, L"11111111111111111112", L"11111111111111111111", 3 },
    { 0x9, L"11111111111111111112", L"11111111111111111111", 3 },
    { 0x8, L"A01", L"a1", 1 },
    { 0x9, L"A01", L"a1", 1 },
    { 0x8, L"a1", L"A01", 3 },
    { 0x9, L"a1", L"A01", 3 },
    { 0x8, L"a01", L"A1", 1 },
    { 0x9, L"a01", L"A1", 1 },
    { 0x8, L"A1", L"a01", 3 },
    { 0x9, L"A1", L"a01", 3 },
    { 0x28, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x29, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x28, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x29, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x20008, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x20009, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x20008, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x20009, L"123", L"\x0661\x0662\x0663", 1 },
    { 0xa, L"\x06f1\x06f2\x06f3", L"123", 2 },
    { 0xb, L"\x06f1\x06f2\x06f3", L"123", 2 },
    { 0xa, L"123", L"\x06f1\x06f2\x06f3", 2 },
    { 0xb, L"123", L"\x06f1\x06f2\x06f3", 2 },
    { 0x28, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x29, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x28, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0x29, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0x20008, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x20009, L"\x06f1\x06f2\x06f3", L"123", 3 },
    { 0x20008, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0x20009, L"123", L"\x06f1\x06f2\x06f3", 1 },
    { 0xa, L"\x0967\x0968\x0969", L"123", 2 },
    { 0xb, L"\x0967\x0968\x0969", L"123", 2 },
    { 0xa, L"123", L"\x0967\x0968\x0969", 2 },
    { 0xb, L"123", L"\x0967\x0968\x0969", 2 },
    { 0x28, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x29, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x28, L"123", L"\x0967\x0968\x0969", 1 },
    { 0x29, L"123", L"\x0967\x0968\x0969", 1 },
    { 0x20008, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x20009, L"\x0967\x0968\x0969", L"123", 3 },
    { 0x20008, L"123", L"\x0967\x0968\x0969", 1 },
    { 0x20009, L"123", L"\x0967\x0968\x0969", 1 },
    { 0xa, L"\xff11\xff12\xff13", L"123", 3 },
    { 0xb, L"\xff11\xff12\xff13", L"123", 3 },
    { 0xa, L"123", L"\xff11\xff12\xff13", 1 },
    { 0xb, L"123", L"\xff11\xff12\xff13", 1 },
    { 0x28, L"\xff11\xff12\xff13", L"123", 3 },
    { 0x29, L"\xff11\xff12\xff13", L"123", 3 },
    { 0x28, L"123", L"\xff11\xff12\xff13", 1 },
    { 0x29, L"123", L"\xff11\xff12\xff13", 1 },
    { 0x0, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x0, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x2, L"\x0661\x0662\x0663", L"123", 2 },
    { 0x2, L"123", L"\x0661\x0662\x0663", 2 },
    { 0x20, L"\x0661\x0662\x0663", L"123", 2 },
    { 0x20, L"123", L"\x0661\x0662\x0663", 2 },
    { 0x0, L"\x0661", L"1", 3 },
    { 0x0, L"1", L"\x0661", 1 },
    { 0x2, L"\x0661", L"1", 2 },
    { 0x2, L"1", L"\x0661", 2 },
    { 0x20, L"\x0661", L"1", 2 },
    { 0x20, L"1", L"\x0661", 2 },
    { 0x0, L"\x0662", L"2", 3 },
    { 0x0, L"2", L"\x0662", 1 },
    { 0x2, L"\x0662", L"2", 2 },
    { 0x2, L"2", L"\x0662", 2 },
    { 0x20, L"\x0662", L"2", 2 },
    { 0x20, L"2", L"\x0662", 2 },
    { 0x40000000, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x40000001, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x40000000, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x40000001, L"123", L"\x0661\x0662\x0663", 1 },
    { 0x1, L"\x0661\x0662\x0663", L"123", 3 },
    { 0x1, L"123", L"\x0661\x0662\x0663", 1 },
    { 0xa, L"a2", L"a10", 1 },
    { 0xa, L"A1", L"a01", 3 },
    { 0xc, L"a2", L"a10", 1 },
    { 0xc, L"A1", L"a01", 3 },
    { 0x1008, L"a2", L"a10", 1 },
    { 0x1008, L"A1", L"a01", 3 },
    { 0x18, L"a2", L"a10", 1 },
    { 0x18, L"A1", L"a01", 3 },
    { 0x20008, L"a2", L"a10", 1 },
    { 0x20008, L"A1", L"a01", 3 },
    { 0x10008, L"a2", L"a10", 1 },
    { 0x10008, L"A1", L"a01", 3 },
    { 0x28, L"a2", L"a10", 1 },
    { 0x28, L"A1", L"a01", 3 },
};

/* the measured cells whose strings are long (the measurement printed only the start of them) */
static PWSTR Repeat(UINT Count, WCHAR Last, WCHAR Pad)
{
    PWSTR String = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(WCHAR));
    UINT i;

    if (!String)
        return NULL;
    for (i = 0; i < Count; i++)
        String[i] = Pad;
    String[Count - 1] = Last;
    String[Count] = 0;
    return String;
}

/* The text of a string for a message: the characters outside ASCII as \\uXXXX, at most 40 characters */
static PCSTR Show(PCWSTR String, char *Buffer)
{
    char *Out = Buffer;
    UINT i;

    for (i = 0; String[i] && i < 40; i++)
    {
        if (String[i] >= 32 && String[i] < 127)
            *Out++ = (char)String[i];
        else
            Out += sprintf(Out, "\\u%04x", String[i]);
    }
    *Out = 0;
    return Buffer;
}

static void CheckBoth(PCWSTR First, PCWSTR Second, DWORD Flags, int Expected, PCSTR Row)
{
    char Text1[300], Text2[300];
    int Result = CompareStringEx(L"en-US", Flags, First, -1, Second, -1, NULL, NULL, 0);

    ok(Result == Expected, "%s: [%s] against [%s], flags 0x%lx: %d, expected %d\n",
       Row, Show(First, Text1), Show(Second, Text2), Flags, Result, Expected);
    Result = CompareStringEx(L"", Flags, First, -1, Second, -1, NULL, NULL, 0);
    ok(Result == Expected, "%s (invariant): [%s] against [%s], flags 0x%lx: %d, expected %d\n",
       Row, Show(First, Text1), Show(Second, Text2), Flags, Result, Expected);
}

static void TestLongRuns(void)
{
    static const UINT Counts[] = { 40, 41, 100, 5000 };
    UINT i, f;
    static const DWORD Flags[] = { SORT_DIGITSASNUMBERS, SORT_DIGITSASNUMBERS | NORM_IGNORECASE };

    for (i = 0; i < RTL_NUMBER_OF(Counts); i++)
    {
        PWSTR A = Repeat(Counts[i], L'1', L'1'), B = Repeat(Counts[i], L'2', L'1');

        ok(A && B, "no memory\n");
        if (!A || !B)
            return;
        for (f = 0; f < RTL_NUMBER_OF(Flags); f++)
        {
            CheckBoth(A, B, Flags[f], CSTR_LESS_THAN, "measured on Windows 10: last differs");
            CheckBoth(B, A, Flags[f], CSTR_GREATER_THAN, "measured on Windows 10: last differs");
        }
        HeapFree(GetProcessHeap(), 0, A);
        HeapFree(GetProcessHeap(), 0, B);
    }
    {
        PWSTR A = Repeat(40, L'1', L'1'), B = Repeat(41, L'1', L'1');

        ok(A && B, "no memory\n");
        if (!A || !B)
            return;
        for (f = 0; f < RTL_NUMBER_OF(Flags); f++)
        {
            CheckBoth(A, B, Flags[f], CSTR_LESS_THAN, "measured on Windows 10: against 41 digits");
            CheckBoth(B, A, Flags[f], CSTR_GREATER_THAN, "measured on Windows 10: against 41 digits");
        }
        HeapFree(GetProcessHeap(), 0, A);
        HeapFree(GetProcessHeap(), 0, B);
    }
    {
        PWSTR A = Repeat(25, L'7', L'0'), B = Repeat(26, L'7', L'0');

        ok(A && B, "no memory\n");
        if (!A || !B)
            return;
        for (f = 0; f < RTL_NUMBER_OF(Flags); f++)
        {
            CheckBoth(A, B, Flags[f], CSTR_GREATER_THAN, "measured on Windows 10: zeros 25 against 26");
            CheckBoth(B, A, Flags[f], CSTR_LESS_THAN, "measured on Windows 10: zeros 25 against 26");
            CheckBoth(A, L"7", Flags[f], CSTR_LESS_THAN, "measured on Windows 10: zeros and 7 against 7");
            CheckBoth(L"7", A, Flags[f], CSTR_GREATER_THAN, "measured on Windows 10: zeros and 7 against 7");
        }
        HeapFree(GetProcessHeap(), 0, A);
        HeapFree(GetProcessHeap(), 0, B);
    }
}


static const struct
{
    DWORD Flags;
    PCWSTR String;
    PCSTR Key;      /* hex, the bytes the call returned, the last one (0) included */
} MeasuredKeys[] =
{
    { SORT_DIGITSASNUMBERS, L"0",     "0d0202fd0101010100" },
    { SORT_DIGITSASNUMBERS, L"00",    "0d0202fc0101010100" },
    { SORT_DIGITSASNUMBERS, L"1",     "0d020323fe0101010100" },
    { SORT_DIGITSASNUMBERS, L"01",    "0d020323fd0101010100" },
    { SORT_DIGITSASNUMBERS, L"9",     "0d02032bfe0101010100" },
    { SORT_DIGITSASNUMBERS, L"10",    "0d020432fe0101010100" },
    { SORT_DIGITSASNUMBERS, L"100",   "0d02052322fe0101010100" },
    /* "a1" and "1a" (0e020d020323fe0101010100, 0d020323fe0e020101010100) are in TestSortKeyLetters */
    { SORT_DIGITSASNUMBERS, L"007",   "0d020329fc0101010100" },
    { SORT_DIGITSASNUMBERS, L"7",     "0d020329fe0101010100" },
    { SORT_DIGITSASNUMBERS, L"\x0661", "0d020323fe010401010100" },
    { SORT_DIGITSASNUMBERS, L"11111111111111111111", "0d021523333333333333333333fe0d020323fe0101010100" },
};

static void TestSortKeys(void)
{
    UINT i, j;
    BYTE Key[200];
    char Hex[500];
    int Length;
    INT Needed;

    for (i = 0; i < RTL_NUMBER_OF(MeasuredKeys); i++)
    {
        SetLastError(0xdeadbeef);
        memset(Key, 0xcc, sizeof(Key));
        Length = LCMapStringEx(L"en-US", LCMAP_SORTKEY | MeasuredKeys[i].Flags, MeasuredKeys[i].String, -1,
                               (LPWSTR)Key, sizeof(Key), NULL, NULL, 0);
        ok(Length > 0 && Length < 100, "key of \"%ls\" with flags 0x%lx: %d, error %lu\n",
           MeasuredKeys[i].String, MeasuredKeys[i].Flags, Length, GetLastError());
        if (Length <= 0 || Length >= 100)
            continue;
        for (j = 0; j < (UINT)Length; j++)
            sprintf(Hex + 2 * j, "%02x", Key[j]);
        ok(!strcmp(Hex, MeasuredKeys[i].Key), "key of \"%ls\" with flags 0x%lx: %s, expected %s\n",
           MeasuredKeys[i].String, MeasuredKeys[i].Flags, Hex, MeasuredKeys[i].Key);

        /* the size query agrees with the key written */
        Needed = LCMapStringEx(L"en-US", LCMAP_SORTKEY | MeasuredKeys[i].Flags, MeasuredKeys[i].String, -1, NULL, 0,
                               NULL, NULL, 0);
        ok(Needed == Length, "size of the key of \"%ls\": %d, the key has %d bytes\n", MeasuredKeys[i].String, Needed, Length);
    }

    /* LCMapStringA refuses the flag */
    SetLastError(0xdeadbeef);
    Length = LCMapStringA(0x0409, LCMAP_SORTKEY | SORT_DIGITSASNUMBERS, "1", -1, (LPSTR)Key, sizeof(Key));
    ok(Length == 0 && GetLastError() == ERROR_INVALID_FLAGS, "LCMapStringA sort key with the flag: %d, error %lu\n",
       Length, GetLastError());
}

/*
 * The keys measured on Windows 10 of "a1" and "1a" (flags 0x8): the digits stand for the group 0d020323fe, the letter a is 0e02 with
 * empty other sections on Windows (the whole keys: 0e020d020323fe0101010100 and 0d020323fe0e020101010100). The weights of
 * letters in this system's collation table are not the ones of Windows (the key of "a" is 0a15 with weights in the
 * second to fourth section), so on ReactOS only the group of the digits is compared.
 */
static void TestSortKeyLetters(void)
{
    static const struct { PCWSTR String; PCSTR WindowsKey; } Keys[] =
    {
        { L"a1", "0e020d020323fe0101010100" },
        { L"1a", "0d020323fe0e020101010100" },
    };
    UINT i, j;
    BYTE Key[200];
    char Hex[500];
    int Length;

    for (i = 0; i < RTL_NUMBER_OF(Keys); i++)
    {
        Length = LCMapStringEx(L"en-US", LCMAP_SORTKEY | SORT_DIGITSASNUMBERS, Keys[i].String, -1, (LPWSTR)Key, sizeof(Key),
                               NULL, NULL, 0);
        ok(Length > 0 && Length < 100, "key of \"%ls\": %d\n", Keys[i].String, Length);
        if (Length <= 0 || Length >= 100)
            continue;
        for (j = 0; j < (UINT)Length; j++)
            sprintf(Hex + 2 * j, "%02x", Key[j]);
        if (IsReactOS())
            ok(strstr(Hex, "0d020323fe") != NULL, "key of \"%ls\": %s has no group of the digit\n", Keys[i].String, Hex);
        else
            ok(!strcmp(Hex, Keys[i].WindowsKey), "key of \"%ls\": %s, expected %s\n", Keys[i].String, Hex, Keys[i].WindowsKey);
    }
}


static void TestHash(void)
{
    DWORD Hash1 = 0, Hash2 = 0;
    int Length;

    Length = LCMapStringEx(L"en-US", LCMAP_HASH | SORT_DIGITSASNUMBERS, L"01", -1, (LPWSTR)&Hash1, sizeof(Hash1),
                           NULL, NULL, 0);
    ok(Length != 0, "hash with the flag: %d, error %lu\n", Length, GetLastError());
    Length = LCMapStringEx(L"en-US", LCMAP_HASH | SORT_DIGITSASNUMBERS, L"1", -1, (LPWSTR)&Hash2, sizeof(Hash2),
                           NULL, NULL, 0);
    ok(Length != 0, "hash with the flag: %d, error %lu\n", Length, GetLastError());
    ok(Hash1 != Hash2, "the hashes of \"01\" and \"1\" with the flag are equal: 0x%08lx\n", Hash1);
}

static void TestMeasuredCells(void)
{
    UINT i;
    int Result;

    for (i = 0; i < RTL_NUMBER_OF(MeasuredCells); i++)
        CheckBoth(MeasuredCells[i].First, MeasuredCells[i].Second, MeasuredCells[i].Flags, MeasuredCells[i].Result,
                  "measured on Windows 10");

    /*
     * Measured on Windows 10, flags 0xc and 0xd (SORT_DIGITSASNUMBERS | NORM_IGNORESYMBOLS [| NORM_IGNORECASE]): Windows gives EQUAL
     * for "a-1" against "a1" in both orders. NOT matched on ReactOS: NORM_IGNORESYMBOLS does not ignore the symbol here.
     * Known and not measured: sortkey.c has a copy of the character type test with swapped arguments (the macro
     * get_char_typeW); no cell of any measurement tells what Windows does for the other characters, so it is not changed
     * here.
     */
    {
        static const DWORD SymbolFlags[] = { SORT_DIGITSASNUMBERS | NORM_IGNORESYMBOLS,
                                             SORT_DIGITSASNUMBERS | NORM_IGNORESYMBOLS | NORM_IGNORECASE };
        UINT f;

        for (f = 0; f < RTL_NUMBER_OF(SymbolFlags); f++)
        {
            todo_if(IsReactOS()) CheckBoth(L"a-1", L"a1", SymbolFlags[f], CSTR_EQUAL, "measured on Windows 10: ");
            todo_if(IsReactOS()) CheckBoth(L"a1", L"a-1", SymbolFlags[f], CSTR_EQUAL, "measured on Windows 10: ");
        }
    }

    /* the LCID forms take the flag, CompareStringA refuses it */
    Result = CompareStringW(LOCALE_USER_DEFAULT, 0x8, L"a2", -1, L"a10", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW(LOCALE_USER_DEFAULT): %d\n", Result);
    Result = CompareStringW(LOCALE_INVARIANT, 0x8, L"a2", -1, L"a10", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW(LOCALE_INVARIANT): %d\n", Result);
    Result = CompareStringW(0x0409, 0x8, L"a2", -1, L"a10", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW(0x0409): %d\n", Result);
    Result = CompareStringW(0x0409, 0x9, L"A2", -1, L"a10", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW(0x0409, 0x9): %d\n", Result);

    SetLastError(0xdeadbeef);
    Result = CompareStringA(LOCALE_USER_DEFAULT, 0x8, "a2", -1, "a10", -1);
    ok(Result == 0 && GetLastError() == ERROR_INVALID_FLAGS, "measured on Windows 10: CompareStringA: %d, error %lu\n", Result, GetLastError());
    SetLastError(0xdeadbeef);
    Result = CompareStringA(0x0409, 0x9, "a2", -1, "a10", -1);
    ok(Result == 0 && GetLastError() == ERROR_INVALID_FLAGS, "measured on Windows 10: CompareStringA 0x9: %d, error %lu\n", Result, GetLastError());
    SetLastError(0xdeadbeef);
    Result = CompareStringA(LOCALE_USER_DEFAULT, 0x8, "a1", -1, "a1", -1);
    ok(Result == 0 && GetLastError() == ERROR_INVALID_FLAGS, "measured on Windows 10: CompareStringA equal: %d, error %lu\n", Result, GetLastError());

    /* CompareStringOrdinal has no flags parameter */
    Result = CompareStringOrdinal(L"a2", -1, L"a10", -1, FALSE);
    ok(Result == CSTR_GREATER_THAN, "measured on Windows 10: CompareStringOrdinal: %d\n", Result);

    /* LOCALE_USE_CP_ACP alone gives the result of the call without it */
    Result = CompareStringW(0x0409, LOCALE_USE_CP_ACP, ArabicOneTwoThree, -1, L"123", -1);
    ok(Result == CSTR_GREATER_THAN, "measured on Windows 10: CompareStringW: %d\n", Result);
    Result = CompareStringW(0x0409, LOCALE_USE_CP_ACP, L"123", -1, ArabicOneTwoThree, -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW reversed: %d\n", Result);
    Result = CompareStringA(0x0409, LOCALE_USE_CP_ACP, "123", -1, "123", -1);
    ok(Result == CSTR_EQUAL, "measured on Windows 10: CompareStringA equal: %d\n", Result);
    Result = CompareStringA(0x0409, LOCALE_USE_CP_ACP, "a", -1, "b", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringA a, b: %d\n", Result);

    /* FIND lines: FindNLSStringEx refuses the flag */
    {
        INT Length = 0, Index;

        SetLastError(0xdeadbeef);
        Index = FindNLSStringEx(L"en-US", 0x8 | FIND_FROMSTART, L"x10y", -1, L"10", -1, &Length, NULL, NULL, 0);
        ok(Index == -1 && GetLastError() == ERROR_INVALID_FLAGS, "measured on Windows 10: FIND FROMSTART: %d, error %lu\n", Index, GetLastError());
        SetLastError(0xdeadbeef);
        Index = FindNLSStringEx(L"en-US", 0x8 | FIND_STARTSWITH, L"10y", -1, L"010", -1, &Length, NULL, NULL, 0);
        ok(Index == -1 && GetLastError() == ERROR_INVALID_FLAGS, "measured on Windows 10: FIND STARTSWITH: %d, error %lu\n", Index, GetLastError());
    }
}

/*
 * Pairs of strings WITHOUT a non-ASCII digit (letters, ASCII digits, punctuation, accented letters, a hyphen, an
 * apostrophe, a dot or a soft hyphen put in, a combining mark added), compared with the 12 flag sets of RegressFlags.
 * - The columns of the flag sets none, NORM_IGNORENONSPACE, NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS,
 *   LINGUISTIC_IGNOREDIACRITIC, LINGUISTIC_IGNOREDIACRITIC | NORM_IGNORESYMBOLS and NORM_IGNOREWIDTH | NORM_IGNORENONSPACE
 *   (RegressMeasured) are results measured on Windows 10 (en-US and the invariant locale gave the same results).
 *   Some of them ReactOS does not give: the cell is todo_ros (RegressCells[].Todo, the bit of the flag set). What
 *   remains: with the flag set none, the zero width space and the full stop are not ignored here where Windows gives
 *   another sign; the combining marks and the soft hyphen outside the cases handled; other symbols than the hyphen,
 *   the apostrophe, the full stop, the space, the underscore and the zero width space with NORM_IGNORESYMBOLS (the
 *   character type test in sortkey.c is a copy with swapped arguments).
 * - The other columns state NO Windows result: the result ReactOS gave BEFORE this change (own data, recorded
 *   2026-12-19), "unchanged from before", because the change is about digits and about the flag sets measured.
 */
static const DWORD RegressFlags[] =
{
    0, NORM_IGNORECASE, NORM_IGNORENONSPACE, NORM_IGNORECASE | NORM_IGNORENONSPACE, NORM_IGNORESYMBOLS,
    NORM_IGNORENONSPACE | NORM_IGNORESYMBOLS, 0x20 /* LINGUISTIC_IGNOREDIACRITIC */,
    0x20 | NORM_IGNORESYMBOLS, 0x10 /* LINGUISTIC_IGNORECASE */, SORT_STRINGSORT, NORM_IGNOREWIDTH,
    NORM_IGNOREWIDTH | NORM_IGNORENONSPACE
};

/* the columns of RegressFlags with a Windows 10 result */
#define REGRESS_MEASURED_MASK ((1 << 0) | (1 << 2) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 11))

static const struct
{
    PCWSTR First;
    PCWSTR Second;
    signed char Result[12];     /* per RegressFlags: 1 less, 2 equal, 3 greater */
    unsigned short Todo;        /* bit per RegressFlags: ReactOS does not give the measured result */
} RegressCells[] =
{
    { L"Xk", L"-Xk", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"-Xk", L"Xk", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"LC", L"L-C", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"L-C", L"LC", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"\x0239_", L"-\x0239_", { 1, 3, 1, 1, 3, 2, 1, 2, 3, 3, 3, 1 }, 0x0 },
    { L"-\x0239_", L"\x0239_", { 3, 1, 3, 3, 1, 2, 3, 2, 1, 1, 1, 3 }, 0x0 },
    { L"S\x200b\x0239\x00e9 O", L"S\x0239\x00e9 O", { 1, 3, 1, 3, 2, 2, 1, 2, 3, 3, 3, 1 }, 0x845 },
    { L"u6_\x00df", L"P", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"XJ", L"XJ\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"-C", L"mca2", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L".nyZ4O", L"nyZ4O", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"O\x00c5\x00f1\x0239U", L"o\x00e5\x00d1\x0239u", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"\x01e9ig1zh", L"e", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"b-\x00f1", L"dW\x0239r", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"M'W", L"nlfv", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"4RNr2", L" wF", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"V\x01e9", L"\x0142" L"3j5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00e8V\x200bzR", L"\x00e8VzR", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"K\x00ad", L"K", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L" -", L" ", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L" ", L"._", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"_u''A", L"_u''A\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"9l3m", L"9l3mc", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"..6Mt", L"..6.Mt", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"uEUw\x0301", L"uEUw", { 3, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"sNf", L"_dVQW1", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"eG", L"e", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"4Nq\x01e9-J4", L"4Nq\x01e9J4", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"e\x00f1", L"d\x00f1", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"IuSTJ", L"H", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"jGW\x00ad", L"jGW", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"\x00dfX", L"\x00dfX\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"-IclhVd", L"IclhVd", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"h  ", L"h-  ", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L".F", L".FP", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"7B4sqe", L"81-b", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"B9aK", L"b9Ak", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"yVW6", L"yZVW6", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00fcy\x00adY", L"\x00fcyY", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"Gnk\x00c5", L"ov", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"2d oR", L"-2d oR", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"\x00adpn\x00f1", L"pn\x00f1", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"9\x00e9-Bs\x00df", L"g\x00fc" L"9r\x00e8", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"p", L"y", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"aGrLaR", L"aGrL\x200b" L"aR", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"h5jp\x00d8" L"e", L"h5j\x00d8" L"e", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"yJ2", L".yJ2", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"gc", L"gcJ", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x01e9SD", L"u4\x0239" L"EZq", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"g", L"rYI\x01e9" L"C", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"zZ", L"zTZ", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"ihH\x0142", L"CHZC\x00d8_", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"pz5", L" z5", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"L7", L"7VI", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"uya", L"\x00c5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"h\x00e8" L"ah", L"-h\x00e8" L"ah", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"GoxBP", L"pLZOU", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"b\x00c5\x00c5Q", L"b\x00c5\x00c5V", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"b\x00fc" L"bF-n", L"b\x00fc.bF-n", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x0142\x00df" L"E ", L"\x0142\x00df" L"E -", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"p\x00e9n3", L"bE5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"vDs", L"vD", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Z", L"fc\x0159WOc", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"vKx\x0239", L"8'Eoh", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Q4s1W-", L"Q4s1W-\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"labv", L"9", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"gmb\x01e9g", L"hN5F_", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"rkMa\x01e9" L"0", L"rkHa\x01e9" L"0", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"sOFb", L"5l7", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Nrs", L"nRS", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"\x200b" L"C", L"C", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L".\x00d8-S", L".\x00d8S", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"\x00f1" L"4Pp", L"\x00f1WPp", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"gM\x00d8", L"gM", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"o-U\x01e9" L"d", L"oU\x01e9" L"d", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"7E", L"gpK5\x0159g", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"7.i", L"7.-i", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"3.", L"3.-", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"A\x0142", L"36kwTN", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"t\x200b", L"t", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"P", L"P\x00d8S", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"9", L"-9", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"6\x00e9\x00df", L"_I", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"jh6", L"\x00c5R\x0239G\x0142" L"3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"ux.gj", L"Vpk\x0142", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"_", L"_-", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"kh\x00c5L", L"UGo", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"9MZ", L"9M-Z", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"sn", L"\x00c5n", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"eKFgg", L"eKFqg", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"-", L"o\x01e9\x00fc" L"CLL", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"y\x00df_\x00c5", L"VJrjQ", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Q", L"Q-", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"'R\x00e8J", L"'r\x00c8j", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"xPn", L"AV00'2", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"y.", L"y", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x00adU", L"U", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"\x0141" L"d", L"\x0142" L"D", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"\x00e8\x0159jGQe", L"Q", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"CYhJP", L"yCYhJP", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"UU\x00e8", L"EU\x00e8", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"b\x00fc" L"a\x00f1", L"b\x00fcu\x00f1", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"-9C", L"9C", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"T", L"T-", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"L ", L"g'F\x00c5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"2", L"2\x00ad", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"YXU\x00f1", L"3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"w", L"wj", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0159", L"H", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Ald\x00e9", L"A-ld\x00e9", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"NYHF", L"\x200bNYHF", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"K6", L"\x00d8" L"bQ0q", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00e9PaQ_O", L"fG4Mp", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"TcG", L"\x00df", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00d8Wuj", L"\x00f8wUJ", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"\x00c5", L"3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"B9", L"B", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"pTt0", L"pT\x200bt0", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x00dfg\x00e9", L"ncOZq", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L".Q\x00e8L2\x0159", L"Q\x00e8L2\x0159", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"HNm", L"L", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"1\x00d8Z", L"1\x00d8Z.", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"ArMeH", L"Ka.", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0159'i0V", L"-_\x00d8", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00fc" L"DovVm", L"DovVm", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L".\x01e9" L"5j", L"cFI1V", { 1, 1, 1, 1, 1, 3, 1, 3, 1, 1, 1, 1 }, 0x0 },
    { L"kbhuB", L"kbhu-B", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L" 007ix", L"D31mD", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"KGse", L"K.Gse", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"42o", L"RZM3g\x00f1", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"ZTT", L"sK\x00d8" L"1D", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00f1w96w", L"vw96w", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L" ", L"\x00ad ", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"\x00f1.3Bx", L"\x00fc" L"7'", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"IP.oS", L"I.oS", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"T", L"p", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"'Y", L"tqP6", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 1, 3, 3 }, 0x0 },
    { L"cSk-", L".cSk-", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"t", L"mpQZx", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"F", L"\x00ad" L"F", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"UH8'\x01e9" L"a", L"F ov90", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"OQ", L"9y2T_s", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"4W4S", L"W4S", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"f\x00e8" L"6", L"rU5", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x01e9", L"h", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x01e9\x0159'P", L"\x01e9\x0159P'P", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L" ", L"\x01e9xpRO", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00c5pO\x0159\x00d8", L"\x00c5.pO\x0159\x00d8", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"VL2", L"V-L2", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"M7\x00fc" L"2V", L"vpj\x0159", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"7KA.v\x00ad" L"e", L"7KA.ve", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"\x00e8Ozti", L"Ozti", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"V", L"\x01e9-U", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"wr1CC", L"wr1CbC", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"p\x00d8L\x00fc", L"xv", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"J", L"blb-", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00c5\x00dfY4", L"\x00c5Y4", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"-kMj", L"kMj", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"aFrFq", L"aFrFq-", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"5glPw", L"5gl\x200bPw", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"F\x00df" L"A\x00ad", L"F\x00df" L"A", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"p.", L"p", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"yss", L"ysR", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00adVCS\x00e8", L"VCS\x00e8", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"4", L"4\x00ad", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"bmN", L"BMn", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"-3\x01e9", L"3\x01e9", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"9\x00f1" L"7\x00c5-", L"9\x00f1" L"7\x00c5", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x0239p\x0142", L"\x0239p\x00ad\x0142", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"C\x01e9" L"BE\x00e9", L"5_vV", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"X\x00e8V", L"H3\x00f1k", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00c5Rj", L"sbff", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"P\x00c5pvXA", L"\x00fc", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"-\x01e9" L"9\x00df" L"6x", L"-\x01e8" L"9SS6X", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"jpj", L"j2j", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00f1" L"B", L"2", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"L", L"bdA", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"oD0Cl\x00d8", L"oS0Cl\x00d8", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"F55HN", L"FD5HN", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"3Zjqi", L"3Zji", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"b", L"-\x0159" L"3\x0142", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 1, 1 }, 0x0 },
    { L"R\x00e8" L"d\x0239o", L"\x01e9GATC\x00e8", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"uxn", L"ux\x200bn", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"o", L"\x0239", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"V", L"v", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"4gf5Z", L"4GF5z", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"B", L"QTo", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"5f5", L"Rw", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"70W\x01e9Q", L"g\x0159y", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"yHhKIdp", L"yHKIdp", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"Y5uq \x0159", L"\x00dfZ\x0239" L"Btf", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"CpU-", L"cPu-", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"zt", L"w_co\x00e8v", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"I_U", L"\x200bI_U", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"k7Co", L"k7Fo", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0159" L"F\x00d8" L"8vu", L"MvwP", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00ad\x00d8", L"\x00d8", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"D7", L"n", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"lSo\x00c5u", L"LsO\x00e5U", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"a-3gX7", L"a3gX7", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"j", L"jE", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"yX", L"\x00d8.dS0", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00e9\x00e8" L"0\x01e9t\x00adj", L"\x00e9\x00e8" L"0\x01e9tj", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"\x00ad" L"98", L"98", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"_Gb--", L"_Gb-", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"f\x00c5" L"3", L"\x00c5" L"3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"3oDLG", L"Rb\x00d8TG", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"nq", L"3q6", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"gKKFZ\x00ad", L"gKKFZ", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"f0E\x00e8n", L"tjK44", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"80", L"GDq", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"R_lm", L"\x00c5_lm", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"sYQh", L"sYQ\x0159", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"d\x00f1" L"4-", L"d\x00f1" L"4", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"P6", L"P6Q", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"8KnSYC", L"\x00f1" L"DOECS", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"ANMFl", L"ANMFl0", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"7_Te-5\x00df", L"7_Te5\x00df", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"\x00e9wS304S", L"\x00e9wS304", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"UzuZ3", L"d", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"d\x00fc\x0301", L"d\x00fc", { 3, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"UvaqZ", L"Uva_Z", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"K", L"a", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L".2729h", L"WT7RM.", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L".m", L".M", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"w", L"w.", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"\x01e8\x01e8q 0l", L"\x01e9\x01e9Q 0L", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"MSiI", L"1", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"8GS \x0159O", L"e0pwa ", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"5MreM", L"X9v", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"_jM\x01e9\x200bm", L"_jM\x01e9m", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"BN6t5", L"8-3\x00e8", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x200b\x0142", L"\x0142", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"Kb-", L"Kb", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"7Ua", L"7\x00adUa", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"DH\x00e8\x00e9-", L"DH\x00e8\x00e9", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"-\x00e9r\x00e9U. ", L"\x00e9r\x00e9U. ", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"8eR3\x0159H", L"8eR3\x0159", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"mt", L"x", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x200b" L"Au_", L"Au_", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"U", L"U\x200b", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"0", L"r\x00f1" L"Fxn", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"m", L"M", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"q_3O\x00df\x00ad", L"q_3O\x00df", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"T\x00fcs\x0142", L"T\x00ad\x00fcs\x0142", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"sXV", L"sXKV", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"SD", L"sC", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"p\x00f1i1O", L"9_c", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"hY6w8", L"mwj\x00f1k", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0239" L"3q", L"JNv", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"lc", L"l-c", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"f-", L"f--", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"NkK", L"NkK\x200b", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"OH", L"\x00e9qKQ", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"3F'xyM", L"3FxyM", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"t1LSq\x00d8\x01e9", L"t1LSq\x01e9", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00e9m", L"Ky80", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"dJgt\x00adG", L"dJgtG", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L".7\x01e9" L"e\x00f1" L"6", L"7\x01e9" L"e\x00f1" L"6", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"wh", L"8", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L".x", L".", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00d8", L"Xrj", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"N3O9Q", L"hO5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L".N\x00f1", L"N\x00f1", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"N", L"_", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"I_lz8", L"i_LZ8", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"f\x00f1H", L"Z2", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"-", L"--", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L" ", L"I", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"5ivQl", L"5iQl", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x01e9'rf", L"M3\x00e8" L"c\x01e9" L"F", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"S", L"'1\x00c5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x0142L'\x00f1_.1", L"\x0142L'\x00f1_1", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"mh", L"md", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"U", L"-U", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"d1", L"D1", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"zotBF", L"2-B", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Gw", L"\x00fcSFb", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"lJQBU2", L"K", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"41anp\x00df", L"41anp\x00df.", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"R", L"r", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"5", L"5\x00ad", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"Pa9dY", L"L\x0239H0l-", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"L.yeD", L"L.y\x00ad" L"eD", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"fR", L"fR\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"\x00f1", L"\x00dfUjrM", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"ki5\x01e9" L"DV", L"ki5\x01e9" L"DVP", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0159" L"3", L"\x00c5\x0159" L"3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"r", L"\x0159y", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"wT", L"Wt", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"K67X", L" .pmq", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"U\x0239", L"U\x00ad\x0239", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"sU", L"U", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"f0zn", L"4e", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"Dx", L"dX", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"fF-s.-", L"fF-s.", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"Lw MC", L"Lw MC\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"0Eb\x00adOC", L"0EbOC", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"Lp", L"lP", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"-\x0142", L"\x0142", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"brc", L"dJDlR", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0239\x0142JDW", L"\x0239\x0142IJDW", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"R0c", L"mJ1G", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"VUAihG", L"pdnV", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"c2bAf", L"RrI", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"J46U", L"Xkvhr", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"fKE", L"1n", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00d8\x00df_ZY\x00ad", L"\x00d8\x00df_ZY", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"\x0159m", L"\x0159m\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"2\x00e9" L"0Hp", L"2\x00c9" L"0hP", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"l6", L"pS", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"R\x00d8", L"g\x00c5i", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"-E-QEH", L"-E-QEH\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"4F.JM", L"4FJM", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"jvi09", L"jvi9", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"Mv", L"kY'\x00f1L", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"W3", L"W.3", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"Pf7", L"PfP", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"w", L"-w", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"_", L"'0I5q", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 1, 1 }, 0x0 },
    { L"-rH", L"-e6iN", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"FV\x00df" L"0\x00adz", L"FV\x00df" L"0z", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"y", L"y\x200b", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"\x00d8", L"e.Z3", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"44lb", L"4n4lb", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"4_Uf", L"4-_Uf", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"Qi\x200bTg\x0239" L"b", L"QiTg\x0239" L"b", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"VMo", L"VMo\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"vya\x00e5I", L"VYA\x00c5i", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"pVG", L"dzzA\x00e8y", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"35fk", L"0K", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"'", L"\x00e9" L"4Tif\x00e8", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"aF\x01e9Ja", L"aF-\x01e9Ja", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L".r", L".\x00adr", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"yc\x00e9\x00e9\x00c5\x0142", L"8l0G", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"6-OXsL", L"6OXsL", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L".yv", L".\x00adyv", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"YMrw\x00c5\x0142", L"YMrw\x00c5.\x0142", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"FoS", L"FomS", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00c5\x00ad" L"A", L"\x00c5" L"A", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"0IpC8n\x00ad", L"0IpC8n", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"-\x00fc" L"4", L"\x00ad-\x00fc" L"4", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 1, 3, 2 }, 0x0 },
    { L"\x01e9T", L"\x01e8t", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"Ya5\x00c5J", L"o6oCeq", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00f1PS", L"\x00f1P'", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"etj.z", L"-etj.z", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"aH.", L"aH", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x0159", L".\x0159", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"HP'", L"H'", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"V-v", L"v-V", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"q\x00d8" L"ae\x200b" L"ey", L"q\x00d8" L"aeey", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"tn-yJ.O", L"tnyJ.O", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"\x00e9Nm", L"V", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"P16", L"P6", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"TC\x00ad" L"aY", L"TCaY", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"So\x00fc" L"d", L"S.o\x00fc" L"d", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"zz", L"dGR'\x00e8k", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"CmA", L"Cm\x200b" L"A", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"75tgQc", L"Y\x01e9" L"cSq", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"cn", L"-cn", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"-TFPR", L"0\x00e9uF", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 1, 3, 3 }, 0x0 },
    { L"v7", L"m8y\x00df" L"7", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"uI5\x0239" L"3", L".uI5\x0239" L"3", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x0239Wz", L"04", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x0142\x00d8j\x0159N", L"\x0141\x00f8J\x0158n", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"UT", L"-_rP\x00e8j", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x00dc" L"4\x00c8Y\x00c8W", L"\x00fc" L"4\x00e8y\x00e8w", { 3, 2, 3, 2, 3, 3, 3, 3, 2, 3, 3, 3 }, 0x0 },
    { L"T", L"Ns7", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"RLCm.J", L"RLCmJ", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"gg", L"g\x0142", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00fc" L"0Ja", L"Z\x00f1P", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"L\x00c5n\x00fc", L"-zBI\x00f1\x00fc", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 1, 1 }, 0x0 },
    { L"H-\x0159" L"cjE", L"H\x0159" L"cjE", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"nx\x0159k.", L"_\x01e9" L"C_HI", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"o", L"1", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"s_", L"IwmvYU", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"0Gz\x00e8K1", L"\x00ad" L"0Gz\x00e8K1", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"E4 83V", L"_\x0239kL", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"mz", L"rqu", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"rd3l", L"rHd3l", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"j6\x0159", L"DIp\x01e9" L"6", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"g\x00df_ Bu", L"\x00e9\x00df_ Bu", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"fI7H\x200bt", L"fI7Ht", { 1, 1, 1, 1, 2, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"\x00c5QS", L"\x00c5\x00adQS", { 2, 3, 2, 3, 3, 2, 2, 2, 3, 3, 3, 2 }, 0x0 },
    { L"H", L"tDC_", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00e8" L"e\x00df\x00e9\x00df.W", L"\x00e8" L"e\x00df\x00e9\x00dfW", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 1, 1, 1 }, 0x0 },
    { L"Tsf\x0159\x00adgh", L"Tsf\x0159gh", { 2, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"eA\x00d8_\x0159" L"C", L"e\x00d8_\x0159" L"C", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x00f1\x00d8" L"CFk", L"-", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"HVB4a", L"a0AiWT", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"6\x00d8", L"6-\x00d8", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"b", L"b", { 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 }, 0x0 },
    { L"Qvm-k\x00f1-", L"Qvmk\x00f1-", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L" P", L"S P", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"x\x00e9ykRO2", L"\x00e9ykRO2", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"egT18", L"egT18\x0301", { 1, 1, 2, 1, 1, 2, 2, 2, 1, 1, 1, 2 }, 0x0 },
    { L"J\x00d8nG5C", L"P\x00e8" L"FTb", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"SvTl-", L"SvTl", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"l", L"L", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"\x01e9\x00c5-8\x0142" L"9", L"\x01e9\x00c5" L"8\x0142" L"9", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"QE", L"E", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"oC9", L"aQWM", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"D.b7C\x00c5", L"Q", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"yzcw\x01e9", L"\x0159o\x00d8_", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"XJ\x00fc" L"2r", L"Q", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"xz'", L"dz'", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"zU\x00fch\x0239T", L"SE\x00fcx", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L" g73H", L" G73h", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
    { L"ALke8", L"HHQdj", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"\x0239-K\x01e9Z", L"\x0239K\x01e9Z", { 3, 3, 3, 3, 3, 2, 3, 2, 3, 1, 3, 3 }, 0x0 },
    { L"'X", L"'-X", { 1, 1, 1, 1, 1, 2, 1, 2, 1, 3, 1, 1 }, 0x0 },
    { L"\x00e8q\x00f1" L"DI0", L"_Wf\x0159", { 3, 3, 3, 3, 3, 1, 3, 1, 3, 3, 3, 3 }, 0x0 },
    { L"vRt", L"\x00fc" L"3KM ", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"\x01e9vi", L"OUP d", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"UP2Q6n", L"\x00c5" L"5", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"sF\x00e9" L"30u", L"GSh_X", { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 }, 0x0 },
    { L"K1", L"yK1", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"J21\x00e8\x0239" L"5", L"\x200bJ21\x00e8\x0239" L"5", { 3, 3, 3, 3, 2, 2, 3, 2, 3, 3, 3, 3 }, 0x0 },
    { L"\x00c5Ih", L"R2vuj", { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, 0x0 },
    { L"pz9\x0158", L"PZ9\x0159", { 1, 2, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1 }, 0x0 },
};

static void TestUnchanged(void)
{
    UINT i, f;

    for (i = 0; i < RTL_NUMBER_OF(RegressCells); i++)
    {
        for (f = 0; f < RTL_NUMBER_OF(RegressFlags); f++)
        {
            char Text1[300], Text2[300];
            BOOL Measured = (REGRESS_MEASURED_MASK >> f) & 1;
            int Result = CompareStringEx(L"en-US", RegressFlags[f], RegressCells[i].First, -1, RegressCells[i].Second, -1,
                                         NULL, NULL, 0);

            todo_if(((RegressCells[i].Todo >> f) & 1) && IsReactOS())
            ok(Result == RegressCells[i].Result[f], "%s: [%s] against [%s], flags 0x%lx: %d, expected %d\n",
               Measured ? "measured on Windows 10" : "unchanged from before", Show(RegressCells[i].First, Text1),
               Show(RegressCells[i].Second, Text2), RegressFlags[f], Result, RegressCells[i].Result[f]);
        }
    }
}

/* The comparison stops at the first difference and reads no further: the strings end at the edge of a page that
 * cannot be read (the winetest of CompareStringW has the same for the flag 0). Every flag set of RegressFlags. */
static void TestStopsAtFirstDifference(void)
{
    SYSTEM_INFO Info;
    char *Buffer;
    DWORD Old;
    PWSTR First, Second;
    UINT f;

    GetSystemInfo(&Info);
    Buffer = VirtualAlloc(NULL, Info.dwPageSize * 4, MEM_COMMIT, PAGE_READWRITE);
    ok(Buffer != NULL, "VirtualAlloc failed with %lu\n", GetLastError());
    if (!Buffer)
        return;
    VirtualProtect(Buffer + Info.dwPageSize, Info.dwPageSize, PAGE_NOACCESS, &Old);
    VirtualProtect(Buffer + 3 * Info.dwPageSize, Info.dwPageSize, PAGE_NOACCESS, &Old);
    First = (PWSTR)(Buffer + Info.dwPageSize - sizeof(WCHAR));
    Second = (PWSTR)(Buffer + 3 * Info.dwPageSize - sizeof(WCHAR));
    *First = 'A';
    *Second = 'B';
    for (f = 0; f < RTL_NUMBER_OF(RegressFlags); f++)
    {
        int Result = CompareStringW(LOCALE_INVARIANT, RegressFlags[f], First, 100, Second, 100);

        ok(Result == CSTR_LESS_THAN, "flags 0x%lx: A against B with a length of 100: %d\n", RegressFlags[f], Result);
    }
    VirtualFree(Buffer, 0, MEM_RELEASE);
}

/*
 * Measured on Windows 10 (en-US and the invariant locale): the strings "x" and a run of digits of one script (the
 * digits two, ten, nine, zero five, five), 11 scripts. With SORT_DIGITSASNUMBERS a run of digits is a number in every one
 * of them (2 < 10, 9 < 10, "05" is not equal to "5": it is the lesser), without it the digits are text (10 < 2). A
 * digit of a script other than ASCII is greater than the ASCII digit of the same value, with and without the flag.
 */
static void TestDigitScripts(void)
{
    static const WCHAR Zeroes[] = { 0x0030, 0x0660, 0x0966, 0x09e6, 0x0a66, 0x0e50, 0x0ed0, 0x0f20, 0x1040, 0x17e0, 0x1810 };
    UINT i, f;

    for (i = 0; i < RTL_NUMBER_OF(Zeroes); i++)
    {
        WCHAR Two[3] = { 'x', Zeroes[i] + 2, 0 }, Ten[4] = { 'x', Zeroes[i] + 1, Zeroes[i], 0 };
        WCHAR Nine[3] = { 'x', Zeroes[i] + 9, 0 }, ZeroFive[4] = { 'x', Zeroes[i], Zeroes[i] + 5, 0 };
        WCHAR Five[3] = { 'x', Zeroes[i] + 5, 0 };
        PCSTR Row = "measured on Windows 10";

        for (f = 0; f < 2; f++)
        {
            DWORD Flags = f ? 0 : SORT_DIGITSASNUMBERS;

            CheckBoth(Two, Ten, Flags, f ? 3 : 1, Row);
            CheckBoth(Ten, Two, Flags, f ? 1 : 3, Row);
            CheckBoth(Nine, Ten, Flags, f ? 3 : 1, Row);
            CheckBoth(Ten, Nine, Flags, f ? 1 : 3, Row);
            CheckBoth(ZeroFive, Five, Flags, 1, Row);
            CheckBoth(Five, L"x5", Flags, Zeroes[i] == 0x0030 ? 2 : 3, Row);
        }
    }
}

static void TestDigitCells(void)
{
    UINT i;
    int Result;

    for (i = 0; i < RTL_NUMBER_OF(DigitCells); i++)
    {
        /*
         * Known difference, not a measured one: with NORM_IGNORESYMBOLS the Devanagari digit two (U+0968) is taken for a
         * symbol and skipped (the character type test in sortkey.c is a copy with swapped arguments, see the note of
         * the change; what Windows does for other characters is not measured, so it is left as it is)
         */
        BOOL Known = DigitCells[i].Flags == NORM_IGNORESYMBOLS &&
                     (wcschr(DigitCells[i].First, 0x0968) || wcschr(DigitCells[i].Second, 0x0968));

        todo_if(Known && IsReactOS())
        CheckBoth(DigitCells[i].First, DigitCells[i].Second, DigitCells[i].Flags, DigitCells[i].Result, DigitCells[i].Id);
    }

    for (i = 0; i < RTL_NUMBER_OF(DigitFinds); i++)
    {
        INT Length = 0, Index;
        DWORD Error;

        SetLastError(0xdeadbeef);
        Index = FindNLSStringEx(L"en-US", DigitFinds[i].Flags | FIND_FROMSTART, DigitFinds[i].Source, -1,
                                DigitFinds[i].Value, -1, &Length, NULL, NULL, 0);
        Error = (Index == -1 && GetLastError() != 0xdeadbeef) ? GetLastError() : 0;
        ok(Index == DigitFinds[i].Index && Error == DigitFinds[i].Error && (Index == -1 || Length == DigitFinds[i].Length),
           "measured on Windows 10: %s FindNLSStringEx flags 0x%lx [%ls] in [%ls]: %d, length %d, error %lu; expected %d, %d, %lu\n",
           DigitFinds[i].Id, DigitFinds[i].Flags, DigitFinds[i].Value, DigitFinds[i].Source, Index, Length, Error,
           DigitFinds[i].Index, DigitFinds[i].Length, DigitFinds[i].Error);
    }


    Result = CompareStringW(LOCALE_USER_DEFAULT, SORT_DIGITSASNUMBERS, L"2", -1, L"10", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringW(LOCALE_USER_DEFAULT, 0x8) 2 against 10: %d\n", Result);
    Result = CompareStringW(LOCALE_USER_DEFAULT, SORT_DIGITSASNUMBERS, L"10", -1, L"2", -1);
    ok(Result == CSTR_GREATER_THAN, "measured on Windows 10: CompareStringW(LOCALE_USER_DEFAULT, 0x8) 10 against 2: %d\n", Result);


    Result = CompareStringA(0x0409, LOCALE_USE_CP_ACP, "abc", -1, "abc", -1);
    ok(Result == CSTR_EQUAL, "measured on Windows 10: CompareStringA abc, abc: %d\n", Result);
    Result = CompareStringA(0x0409, LOCALE_USE_CP_ACP, "123", -1, "124", -1);
    ok(Result == CSTR_LESS_THAN, "measured on Windows 10: CompareStringA 123, 124: %d\n", Result);
    Result = CompareStringA(0x0409, LOCALE_USE_CP_ACP, "124", -1, "123", -1);
    ok(Result == CSTR_GREATER_THAN, "measured on Windows 10: CompareStringA 124, 123: %d\n", Result);
}

START_TEST(CompareStringDigitsAsNumbers)
{
    TestMeasuredCells();
    TestDigitCells();
    TestUnchanged();
    TestDigitScripts();
    TestStopsAtFirstDifference();
    TestLongRuns();
    TestSortKeys();
    TestSortKeyLetters();
    TestHash();

    /*
     * ReactOS only (these state no Windows result): LOCALE_USE_CP_ACP only chooses the code page of the ANSI function;
     * on the wide functions the result is the one of the call without it.
     */
    if (IsReactOS())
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

        /* FindNLSStringEx does not take LOCALE_USE_CP_ACP: the script of the digit is not ignored through it */
        {
            static const WCHAR Source[] = { 'x', 0x0665, 'y', 0 };
            INT Index = FindNLSStringEx(L"en-US", FIND_FROMSTART | LOCALE_USE_CP_ACP, Source, -1, L"5", -1, NULL, NULL, NULL, 0);

            ok(Index == -1, "FindNLSStringEx with LOCALE_USE_CP_ACP finds the ASCII digit in the Arabic-Indic one: %d\n", Index);
        }
    }
}
