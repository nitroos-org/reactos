/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Every locale name and LCID of the recorded rows of the reference: LocaleNameToLCID, IsValidLocaleName,
 *              ResolveLocaleName, GetLocaleInfoEx, LCIDToLocaleName, IsValidLocale and EnumSystemLocalesEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The rows are in LocaleNameRows.h: the output of our own probe on the Windows Server 2022 reference (API results only).
 * English name, LOCALE_ILANGUAGE and code page of the names are compared and counted, but a difference is not a failure:
 * those values come from CLDR and from the parent chain here.
 */

#include "precomp.h"

#include <winnls.h>

#ifndef LOCALE_ALLOW_NEUTRAL_NAMES
#define LOCALE_ALLOW_NEUTRAL_NAMES 0x08000000
#endif
#ifndef LOCALE_WINDOWS
#define LOCALE_WINDOWS 0x00000001
#endif
#ifndef LOCALE_ALTERNATE_SORTS
#define LOCALE_ALTERNATE_SORTS 0x00000004
#endif
#ifndef LOCALE_NEUTRALDATA
#define LOCALE_NEUTRALDATA 0x00000010
#endif
#ifndef LOCALE_SPECIFICDATA
#define LOCALE_SPECIFICDATA 0x00000020
#endif
#ifndef LOCALE_SENGLISHLANGUAGENAME
#define LOCALE_SENGLISHLANGUAGENAME 0x00001001
#endif

typedef LCID (WINAPI *PFN_LocaleNameToLCID)(LPCWSTR, DWORD);
typedef BOOL (WINAPI *PFN_IsValidLocaleName)(LPCWSTR);
typedef int (WINAPI *PFN_ResolveLocaleName)(LPCWSTR, LPWSTR, int);
typedef int (WINAPI *PFN_GetLocaleInfoEx)(LPCWSTR, LCTYPE, LPWSTR, int);
typedef int (WINAPI *PFN_LCIDToLocaleName)(LCID, LPWSTR, int, DWORD);
typedef BOOL (CALLBACK *PFN_ENUMPROCEX)(LPWSTR, DWORD, LPARAM);
typedef BOOL (WINAPI *PFN_EnumSystemLocalesEx)(PFN_ENUMPROCEX, DWORD, LPARAM, LPVOID);

#include "LocaleNameRows.h"

static PFN_LocaleNameToLCID pLocaleNameToLCID;
static PFN_IsValidLocaleName pIsValidLocaleName;
static PFN_ResolveLocaleName pResolveLocaleName;
static PFN_GetLocaleInfoEx pGetLocaleInfoEx;
static PFN_LCIDToLocaleName pLCIDToLocaleName;
static PFN_EnumSystemLocalesEx pEnumSystemLocalesEx;

static void
Widen(const char *Ascii, WCHAR *Wide)
{
    while ((*Wide++ = (WCHAR)(UCHAR)*Ascii++)) {}
}

static BOOL
SameAscii(const WCHAR *Wide, const char *Ascii)
{
    while (*Wide && *Ascii)
    {
        if (*Wide++ != (WCHAR)(UCHAR)*Ascii++)
            return FALSE;
    }
    return !*Wide && !*Ascii;
}

static void
TestNames(void)
{
    ULONG i, EnglishDiff = 0, ILangDiff = 0, AcpDiff = 0;

    for (i = 0; i < ARRAYSIZE(g_NameRows); i++)
    {
        WCHAR Name[100], Buffer[200];
        LPCWSTR Arg = NULL;
        const char *Row = g_NameRows[i].Name ? g_NameRows[i].Name : "<NULL>";
        LCID Lcid;
        int Ret;

        if (g_NameRows[i].Name)
        {
            Widen(g_NameRows[i].Name, Name);
            Arg = Name;
        }
        /* NULL is the user default locale: its LCID is the one of this system, not of the probe */
        if (!Arg)
            continue;

        Lcid = pLocaleNameToLCID(Arg, 0);
        ok(Lcid == g_NameRows[i].Lntl0, "[%s] LocaleNameToLCID(0): 0x%lx, expected 0x%lx\n", Row, Lcid, g_NameRows[i].Lntl0);
        Lcid = pLocaleNameToLCID(Arg, LOCALE_ALLOW_NEUTRAL_NAMES);
        ok(Lcid == g_NameRows[i].Lntln, "[%s] LocaleNameToLCID(neutral): 0x%lx, expected 0x%lx\n", Row, Lcid, g_NameRows[i].Lntln);
        ok(!!pIsValidLocaleName(Arg) == g_NameRows[i].Valid, "[%s] IsValidLocaleName: expected %d\n", Row, g_NameRows[i].Valid);

        Buffer[0] = L'?';
        Buffer[1] = 0;
        Ret = pResolveLocaleName(Arg, Buffer, ARRAYSIZE(Buffer));
        ok(Ret == g_NameRows[i].ResolveRet, "[%s] ResolveLocaleName returned %d, expected %d\n", Row, Ret, g_NameRows[i].ResolveRet);
        if (Ret && g_NameRows[i].Resolve)
            ok(SameAscii(Buffer, g_NameRows[i].Resolve), "[%s] ResolveLocaleName: '%ls', expected '%s'\n", Row, Buffer, g_NameRows[i].Resolve);

        Buffer[0] = L'?';
        Buffer[1] = 0;
        Ret = pGetLocaleInfoEx(Arg, LOCALE_SNAME, Buffer, ARRAYSIZE(Buffer));
        ok(Ret == g_NameRows[i].SNameRet, "[%s] GetLocaleInfoEx(SNAME) returned %d, expected %d\n", Row, Ret, g_NameRows[i].SNameRet);
        if (Ret && g_NameRows[i].SName)
            ok(SameAscii(Buffer, g_NameRows[i].SName), "[%s] SNAME '%ls', expected '%s'\n", Row, Buffer, g_NameRows[i].SName);

        if (g_NameRows[i].English)
        {
            Buffer[0] = 0;
            pGetLocaleInfoEx(Arg, LOCALE_SENGLISHLANGUAGENAME, Buffer, ARRAYSIZE(Buffer));
            if (!SameAscii(Buffer, g_NameRows[i].English))
                EnglishDiff++;
            Buffer[0] = 0;
            pGetLocaleInfoEx(Arg, LOCALE_ILANGUAGE, Buffer, ARRAYSIZE(Buffer));
            if (g_NameRows[i].ILang && !SameAscii(Buffer, g_NameRows[i].ILang))
                ILangDiff++;
            Buffer[0] = 0;
            pGetLocaleInfoEx(Arg, LOCALE_IDEFAULTANSICODEPAGE, Buffer, ARRAYSIZE(Buffer));
            if (g_NameRows[i].Acp && !SameAscii(Buffer, g_NameRows[i].Acp))
                AcpDiff++;
        }
    }
    trace("%u name rows; English name differs in %lu, LOCALE_ILANGUAGE in %lu, ANSI code page in %lu rows\n",
          (UINT)ARRAYSIZE(g_NameRows), EnglishDiff, ILangDiff, AcpDiff);
}

static void
TestLcids(void)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(g_LcidRows); i++)
    {
        WCHAR Buffer[200];
        ULONG Lcid = g_LcidRows[i].Lcid;
        int Ret;

        Buffer[0] = 0;
        Ret = pLCIDToLocaleName(Lcid, Buffer, ARRAYSIZE(Buffer), 0);
        ok(Ret == g_LcidRows[i].Ret0, "0x%lx: LCIDToLocaleName returned %d, expected %d\n", Lcid, Ret, g_LcidRows[i].Ret0);
        if (Ret && g_LcidRows[i].Ret0)
            ok(SameAscii(Buffer, g_LcidRows[i].Name0), "0x%lx: LCIDToLocaleName '%ls', expected '%s'\n", Lcid, Buffer, g_LcidRows[i].Name0);

        Buffer[0] = 0;
        Ret = pLCIDToLocaleName(Lcid, Buffer, ARRAYSIZE(Buffer), LOCALE_ALLOW_NEUTRAL_NAMES);
        ok(Ret == g_LcidRows[i].RetN, "0x%lx: LCIDToLocaleName(neutral) returned %d, expected %d\n", Lcid, Ret, g_LcidRows[i].RetN);
        if (Ret && g_LcidRows[i].RetN)
            ok(SameAscii(Buffer, g_LcidRows[i].NameN), "0x%lx: LCIDToLocaleName(neutral) '%ls', expected '%s'\n", Lcid, Buffer, g_LcidRows[i].NameN);

        ok(!!IsValidLocale(Lcid, LCID_SUPPORTED) == g_LcidRows[i].Supported, "0x%lx: IsValidLocale(SUPPORTED): expected %d\n", Lcid, g_LcidRows[i].Supported);
        ok(!!IsValidLocale(Lcid, LCID_INSTALLED) == g_LcidRows[i].Installed, "0x%lx: IsValidLocale(INSTALLED): expected %d\n", Lcid, g_LcidRows[i].Installed);
    }
}

struct EnumState
{
    ULONG Count;
    BOOL Seen[sizeof(g_EnumRows) / sizeof(g_EnumRows[0])];
    ULONG Flags;
};

static BOOL CALLBACK
EnumProc(LPWSTR Name, DWORD Flags, LPARAM Param)
{
    struct EnumState *State = (struct EnumState *)Param;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(g_EnumRows); i++)
    {
        if (SameAscii(Name, g_EnumRows[i].Name))
        {
            ok(!State->Seen[i], "'%ls' is listed twice\n", Name);
            State->Seen[i] = TRUE;
            ok(Flags == g_EnumRows[i].Flags, "'%ls': flags 0x%lx, expected 0x%lx\n", Name, (ULONG)Flags, g_EnumRows[i].Flags);
            State->Count++;
            return TRUE;
        }
    }
    ok(0, "'%ls' is listed, but not in the rows (flags 0x%lx)\n", Name, (ULONG)Flags);
    return TRUE;
}

static void
TestEnum(void)
{
    static const ULONG Filters[] = { 0, LOCALE_WINDOWS, LOCALE_ALTERNATE_SORTS, LOCALE_NEUTRALDATA, LOCALE_SPECIFICDATA };
    ULONG f, i, Expected;
    struct EnumState *State = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*State));

    if (!State)
        return;
    for (f = 0; f < ARRAYSIZE(Filters); f++)
    {
        ZeroMemory(State, sizeof(*State));
        ok(pEnumSystemLocalesEx(EnumProc, Filters[f], (LPARAM)State, NULL), "EnumSystemLocalesEx(0x%lx) failed\n", Filters[f]);
        Expected = 0;
        for (i = 0; i < ARRAYSIZE(g_EnumRows); i++)
        {
            BOOL In = !Filters[f] || (g_EnumRows[i].Flags & Filters[f]);

            /* the invariant locale is listed with the neutral locales, not with the specific ones */
            if (!g_EnumRows[i].Name[0] && Filters[f] == LOCALE_NEUTRALDATA)
                In = TRUE;
            if (!g_EnumRows[i].Name[0] && Filters[f] == LOCALE_SPECIFICDATA)
                In = FALSE;
            if (In)
                Expected++;
            ok(State->Seen[i] == In, "EnumSystemLocalesEx(0x%lx): '%s' %s\n", Filters[f], g_EnumRows[i].Name,
               State->Seen[i] ? "is listed" : "is not listed");
        }
        ok(State->Count == Expected, "EnumSystemLocalesEx(0x%lx) listed %lu names, expected %lu\n", Filters[f], State->Count, Expected);
    }
    HeapFree(GetProcessHeap(), 0, State);
}

START_TEST(LocaleNameRows)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");

    pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(Kernel32, "LocaleNameToLCID");
    pIsValidLocaleName = (PFN_IsValidLocaleName)GetProcAddress(Kernel32, "IsValidLocaleName");
    pResolveLocaleName = (PFN_ResolveLocaleName)GetProcAddress(Kernel32, "ResolveLocaleName");
    pGetLocaleInfoEx = (PFN_GetLocaleInfoEx)GetProcAddress(Kernel32, "GetLocaleInfoEx");
    pLCIDToLocaleName = (PFN_LCIDToLocaleName)GetProcAddress(Kernel32, "LCIDToLocaleName");
    pEnumSystemLocalesEx = (PFN_EnumSystemLocalesEx)GetProcAddress(Kernel32, "EnumSystemLocalesEx");
    if (!pLocaleNameToLCID || !pIsValidLocaleName || !pResolveLocaleName || !pGetLocaleInfoEx || !pLCIDToLocaleName ||
        !pEnumSystemLocalesEx)
    {
        skip("the locale name functions are not exported\n");
        return;
    }

    /* LCIDToLocaleName(0x1000) names the most recent custom name once one was used: the LCID rows come first */
    TestLcids();
    TestNames();
    TestEnum();
}
