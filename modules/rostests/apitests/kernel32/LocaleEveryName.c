/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Every locale name of the kernel32 locale data resolves through LocaleNameToLCID and GetLocaleInfoEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * The names come from the locale resources of kernel32 (the same enumeration that EnumSystemLocalesEx is built on,
 * but without its filter). Windows 10 does not know some of them: GetLocaleInfoEx fails with ERROR_INVALID_PARAMETER
 * for "nl-SR" (a Wine extension, not in MS-LCID), and for the languages whose data was hand written (Esperanto,
 * Asturian, Cornish, Manx, Walloon). Those names have no LCID of their own: they are custom locales (LCID 0x1000), and
 * the reference lists all of them but "wa-BE" (and the old Serbian names "sr-Latn-CS" and "sr-Cyrl-CS" of the data);
 * every other name must resolve to its own LCID and report its own name.
 */

#include "precomp.h"

#include <winnls.h>
#include <winuser.h>

#ifndef LOCALE_ALLOW_NEUTRAL_NAMES
#define LOCALE_ALLOW_NEUTRAL_NAMES 0x08000000
#endif

typedef LCID (WINAPI *PFN_LocaleNameToLCID)(LPCWSTR, DWORD);
typedef int (WINAPI *PFN_GetLocaleInfoEx)(LPCWSTR, LCTYPE, LPWSTR, int);
typedef BOOL (CALLBACK *PFN_ENUMPROCEX)(LPWSTR, DWORD, LPARAM);
typedef BOOL (WINAPI *PFN_EnumSystemLocalesEx)(PFN_ENUMPROCEX, DWORD, LPARAM, LPVOID);

/* Names of the locale data that Windows 10 does not know. The data also has "eo-AA", but it shares the language
 * id of "eo", so the resource enumeration sees one of the two. */
static const PCWSTR NotWindows[] =
{
    L"ast-ES", L"eo", L"gv-IM", L"kw-GB", L"nl-SR", L"wa-BE"
};

static PFN_LocaleNameToLCID pLocaleNameToLCID;
static PFN_GetLocaleInfoEx pGetLocaleInfoEx;
static ULONG g_Names, g_Resolved, g_Unknown;

/* the names EnumSystemLocalesEx lists */
static WCHAR g_Listed[1000][24];
static ULONG g_ListedCount;

static BOOL
IsListed(PCWSTR Name)
{
    ULONG i;

    for (i = 0; i < g_ListedCount && i < ARRAYSIZE(g_Listed); i++)
        if (!_wcsicmp(Name, g_Listed[i]))
            return TRUE;
    return FALSE;
}

static BOOL
IsNotWindows(PCWSTR Name)
{
    ULONG i;

    for (i = 0; i < ARRAYSIZE(NotWindows); i++)
        if (!_wcsicmp(Name, NotWindows[i]))
            return TRUE;
    return FALSE;
}

static BOOL CALLBACK
EnumLanguageProc(HMODULE Module, LPCWSTR Type, LPCWSTR Name, WORD Lang, LONG_PTR Param)
{
    WCHAR Buffer[128], ExName[128];
    LCID Lcid = MAKELCID(Lang, SORT_DEFAULT), Resolved;
    int Ret;

    if (PRIMARYLANGID(Lang) == LANG_NEUTRAL)
        return TRUE;
    if (!GetLocaleInfoW(Lcid, LOCALE_SNAME | LOCALE_NOUSEROVERRIDE, Buffer, ARRAYSIZE(Buffer)) || !Buffer[0])
        return TRUE;
    g_Names++;

    /* every locale of the data is a valid locale (intl.cpl and the setup list the locales by this check) */
    ok(IsValidLocale(Lcid, LCID_INSTALLED), "%ls (0x%04x): IsValidLocale is FALSE\n", Buffer, Lang);

    /* the reference lists every name of the data but Walloon (wa-BE), which has no row there and is a custom locale */
    ok(IsListed(Buffer) == (_wcsicmp(Buffer, L"wa-BE") && _wcsicmp(Buffer, L"sr-Latn-CS") && _wcsicmp(Buffer, L"sr-Cyrl-CS")),
       "%ls: EnumSystemLocalesEx %s it\n", Buffer, IsListed(Buffer) ? "lists" : "does not list");

    if (IsNotWindows(Buffer))
    {
        g_Unknown++;
        /* A well-formed tag without a locale is a custom locale (recorded on Windows Server 2022: LocaleNameToLCID
           answers LOCALE_CUSTOM_UNSPECIFIED, GetLocaleInfoEx the invariant data under the name given) */
        SetLastError(0xdeadbeef);
        Resolved = pLocaleNameToLCID(Buffer, LOCALE_ALLOW_NEUTRAL_NAMES);
        ok(Resolved == LOCALE_CUSTOM_UNSPECIFIED, "%ls: LocaleNameToLCID returned 0x%lx, expected 0x1000\n", Buffer, Resolved);
        SetLastError(0xdeadbeef);
        Ret = pGetLocaleInfoEx(Buffer, LOCALE_SNAME, ExName, ARRAYSIZE(ExName));
        ok(Ret == (int)wcslen(Buffer) + 1 && !wcscmp(ExName, Buffer), "%ls: GetLocaleInfoEx returned %d '%ls'\n", Buffer, Ret, ExName);
        Ret = pGetLocaleInfoEx(Buffer, LOCALE_SENGLISHLANGUAGENAME, ExName, ARRAYSIZE(ExName));
        /* a listed name has the English name of its language, "wa-BE" (not listed) is an unknown language */
        ok(Ret > 0 && (!wcsncmp(ExName, L"Unknown Language (", 18)) == !IsListed(Buffer),
           "%ls: SENGLISHLANGUAGENAME returned %d '%ls'\n", Buffer, Ret, ExName);
        return TRUE;
    }

    SetLastError(0xdeadbeef);
    Resolved = pLocaleNameToLCID(Buffer, LOCALE_ALLOW_NEUTRAL_NAMES);
    ok(Resolved != 0, "%ls (0x%04x): LocaleNameToLCID failed (error %lu)\n", Buffer, Lang, GetLastError());
    if (Resolved)
    {
        g_Resolved++;
        ok(LANGIDFROMLCID(Resolved) == Lang, "%ls: LocaleNameToLCID returned 0x%lx, expected 0x%04x\n",
           Buffer, Resolved, Lang);
    }

    RtlFillMemory(ExName, sizeof(ExName), 0xcc);
    SetLastError(0xdeadbeef);
    Ret = pGetLocaleInfoEx(Buffer, LOCALE_SNAME, ExName, ARRAYSIZE(ExName));
    ok(Ret == (int)wcslen(Buffer) + 1, "%ls: GetLocaleInfoEx returned %d (error %lu)\n", Buffer, Ret, GetLastError());
    if (Ret > 0)
        ok(!wcscmp(ExName, Buffer), "%ls: GetLocaleInfoEx(LOCALE_SNAME) returned '%ls'\n", Buffer, ExName);
    return TRUE;
}

static BOOL CALLBACK
EnumExProc(LPWSTR Name, DWORD Flags, LPARAM Param)
{
    /* the invariant locale (empty name) is listed, but has no resource of its own */
    if (Name[0])
    {
        if (*(PULONG)Param < ARRAYSIZE(g_Listed))
            wcsncpy(g_Listed[*(PULONG)Param], Name, ARRAYSIZE(g_Listed[0]) - 1);
        (*(PULONG)Param)++;
    }
    return TRUE;
}

START_TEST(LocaleEveryName)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    PFN_EnumSystemLocalesEx pEnumSystemLocalesEx;

    pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(Kernel32, "LocaleNameToLCID");
    pGetLocaleInfoEx = (PFN_GetLocaleInfoEx)GetProcAddress(Kernel32, "GetLocaleInfoEx");
    pEnumSystemLocalesEx = (PFN_EnumSystemLocalesEx)GetProcAddress(Kernel32, "EnumSystemLocalesEx");
    if (!pLocaleNameToLCID || !pGetLocaleInfoEx || !pEnumSystemLocalesEx)
    {
        skip("LocaleNameToLCID, GetLocaleInfoEx or EnumSystemLocalesEx not found\n");
        return;
    }

    ok(pEnumSystemLocalesEx(EnumExProc, LOCALE_ALL, (LPARAM)&g_ListedCount, NULL), "EnumSystemLocalesEx failed\n");
    ok(g_ListedCount < ARRAYSIZE(g_Listed), "%lu names listed\n", g_ListedCount);

    if (!EnumResourceLanguagesW(Kernel32, (LPCWSTR)RT_STRING, MAKEINTRESOURCEW((LOCALE_SNAME >> 4) + 1),
                                EnumLanguageProc, 0))
    {
        skip("The locale resources of kernel32 cannot be enumerated (error %lu)\n", GetLastError());
        return;
    }

    ok(g_Names > 200, "Only %lu locale names found\n", g_Names);
    ok(g_Unknown == ARRAYSIZE(NotWindows), "%lu of the %u names of the non-Windows list are in the locale data\n",
       g_Unknown, (UINT)ARRAYSIZE(NotWindows));
    ok(g_Resolved == g_Names - g_Unknown, "%lu names resolved, expected %lu\n", g_Resolved, g_Names - g_Unknown);
    trace("%lu locale names, %lu resolved, %lu not known to Windows 10\n", g_Names, g_Resolved, g_Unknown);

    ok(g_ListedCount > g_Names, "EnumSystemLocalesEx lists %lu names, the data has %lu\n", g_ListedCount, g_Names);
}
