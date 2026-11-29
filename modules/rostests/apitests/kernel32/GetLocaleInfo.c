/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for GetLocaleInfo(Ex)
 * PROGRAMMER:      Timo Kreuzer <timo.kreuzer@reactos.org>
 */

#include "precomp.h"

#ifndef LOCALE_SPARENT
#define LOCALE_SPARENT 0x6d
#endif

typedef
int
WINAPI
FN_GetLocaleInfoEx(
    _In_opt_ LPCWSTR lpLocaleName,
    _In_ LCTYPE  LCType,
    _Out_opt_ LPWSTR lpLCData,
    _In_ int cchData);

FN_GetLocaleInfoEx* pGetLocaleInfoEx = NULL;

static void Test_GetLocaleInfoEx(void)
{
    HMODULE hmodKernel32;
    int Ret;
    ULONG CodePage;

    hmodKernel32 = GetModuleHandleW(L"kernel32.dll");
    pGetLocaleInfoEx = (FN_GetLocaleInfoEx*)GetProcAddress(hmodKernel32, "GetLocaleInfoEx");
    if (pGetLocaleInfoEx == NULL)
    {
        hmodKernel32 = LoadLibraryW(L"kernel32_vista.dll");
        pGetLocaleInfoEx = (FN_GetLocaleInfoEx*)GetProcAddress(hmodKernel32, "GetLocaleInfoEx");
        if (pGetLocaleInfoEx == NULL)
        {
            skip("GetLocaleInfoEx not found in kernel32.dll\n");
            return;
        }
    }

    // Test normal usage
    Ret = pGetLocaleInfoEx(L"en-US",
                           LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                           (WCHAR*)&CodePage,
                           sizeof(DWORD) / sizeof(WCHAR));
    ok_eq_int(Ret, 2);
    ok_eq_long(CodePage, 1252ul);

    // Test with neutral locale
    Ret = pGetLocaleInfoEx(L"en",
                           LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                           NULL,
                           0);
    ok_eq_int(Ret, 2);
    ok_eq_long(CodePage, 1252ul);

    // Test with NULL locale name
    CodePage = 0xdeadbeef;
    Ret = pGetLocaleInfoEx(NULL,
                           LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                           (WCHAR *)&CodePage,
                           sizeof(DWORD) /sizeof(WCHAR));
    ok_eq_int(Ret, 2);
    ok_eq_long(CodePage, 1252ul);

    // Test with empty locale name
    CodePage = 0xdeadbeef;
    Ret = pGetLocaleInfoEx(L"",
                           LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                           (WCHAR *)&CodePage,
                           sizeof(DWORD) /sizeof(WCHAR));
    ok_eq_int(Ret, 2);
    ok_eq_long(CodePage, 1252ul);

    // Test with invalid locale name
    CodePage = 0xdeadbeef;
    Ret = pGetLocaleInfoEx(L"invalid",
                           LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                           (WCHAR *)&CodePage,
                           sizeof(DWORD) /sizeof(WCHAR));
    ok_eq_int(Ret, 0);
    ok_eq_long(GetLastError(), (ULONG)ERROR_INVALID_PARAMETER);
    ok(CodePage == 0xdeadbeef, "CodePage should not have been modified: %lx\n", CodePage);

    // A neutral name keeps its name and its parent, with LOCALE_NOUSEROVERRIDE too (the .NET culture chain)
    {
        static const struct { PCWSTR Locale; LCTYPE Type; PCWSTR Expected; } Names[] =
        {
            { L"en-US", LOCALE_SNAME, L"en-US" },
            { L"en-US", LOCALE_SPARENT, L"en" },
            { L"en-US", LOCALE_SPARENT | LOCALE_NOUSEROVERRIDE, L"en" },
            { L"en", LOCALE_SNAME, L"en" },
            { L"en", LOCALE_SNAME | LOCALE_NOUSEROVERRIDE, L"en" },
            { L"en", LOCALE_SPARENT, L"" },
            { L"en", LOCALE_SPARENT | LOCALE_NOUSEROVERRIDE, L"" },
            { L"de", LOCALE_SPARENT | LOCALE_NOUSEROVERRIDE, L"" },
            { L"", LOCALE_SNAME, L"" },
            { L"", LOCALE_SPARENT, L"" },
            { L"", LOCALE_SPARENT | LOCALE_NOUSEROVERRIDE, L"" },
        };
        WCHAR Buffer[85];
        ULONG i;

        for (i = 0; i < _countof(Names); i++)
        {
            Buffer[0] = L'?';
            Buffer[1] = 0;
            Ret = pGetLocaleInfoEx(Names[i].Locale, Names[i].Type, Buffer, _countof(Buffer));
            ok(Ret == (INT)wcslen(Names[i].Expected) + 1, "%ls 0x%lx: returned %d\n", Names[i].Locale, Names[i].Type, Ret);
            ok(!wcscmp(Buffer, Names[i].Expected), "%ls 0x%lx: got '%ls', expected '%ls'\n",
               Names[i].Locale, Names[i].Type, Buffer, Names[i].Expected);
        }
    }
}

/* Measured on Windows 10 22H2 (19045), x64 and x86 with the same results */
static void Test_FontSignatureAndCustomLcid(void)
{
    typedef int (WINAPI *PFN_LCIDToLocaleName)(LCID, LPWSTR, int, DWORD);
    PFN_LCIDToLocaleName pLCIDToLocaleName;
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    struct { DWORD lsUsb[4]; DWORD lsCsbDefault[2]; DWORD lsCsbSupported[2]; } Sig; /* LOCALESIGNATURE */
    WCHAR Name[85];
    INT Ret;

    /* the invariant locale has the Latin signature of en-US: usb {3, 0, 0, 0x80000000}, default code pages 1 and
       0x80000000, and supports only code page 1252 (the first supported word is 1) */
    memset(&Sig, 0xcc, sizeof(Sig));
    Ret = GetLocaleInfoW(0x7f, LOCALE_FONTSIGNATURE, (LPWSTR)&Sig, sizeof(Sig) / sizeof(WCHAR));
    ok(Ret == sizeof(Sig) / sizeof(WCHAR), "invariant: returned %d\n", Ret);
    ok(Sig.lsUsb[0] == 3 && Sig.lsUsb[1] == 0 && Sig.lsUsb[2] == 0 && Sig.lsUsb[3] == 0x80000000,
       "invariant: usb %08lx %08lx %08lx %08lx\n", Sig.lsUsb[0], Sig.lsUsb[1], Sig.lsUsb[2], Sig.lsUsb[3]);
    ok(Sig.lsCsbDefault[0] == 1 && Sig.lsCsbDefault[1] == 0x80000000,
       "invariant: default csb %08lx %08lx\n", Sig.lsCsbDefault[0], Sig.lsCsbDefault[1]);
    ok(Sig.lsCsbSupported[0] == 1, "invariant: supported csb %08lx\n", Sig.lsCsbSupported[0]);

    /* LOCALE_CUSTOM_UNSPECIFIED names the user default locale (en-US here, which is the test default) */
    pLCIDToLocaleName = (PFN_LCIDToLocaleName)GetProcAddress(hKernel32, "LCIDToLocaleName");
    if (!pLCIDToLocaleName)
    {
        hKernel32 = LoadLibraryW(L"kernel32_vista.dll");
        if (hKernel32)
            pLCIDToLocaleName = (PFN_LCIDToLocaleName)GetProcAddress(hKernel32, "LCIDToLocaleName");
    }
    if (!pLCIDToLocaleName)
    {
        skip("LCIDToLocaleName not found\n");
        return;
    }
    {
        WCHAR UserName[85];
        INT UserRet = pLCIDToLocaleName(GetUserDefaultLCID(), UserName, _countof(UserName), 0);

        wcscpy(Name, L"?");
        SetLastError(0xdeadbeef);
        Ret = pLCIDToLocaleName(0x1000, Name, _countof(Name), 0);
        ok(Ret == UserRet && Ret != 0, "0x1000: returned %d, user default %d (error %lu)\n", Ret, UserRet, GetLastError());
        ok(!wcscmp(Name, UserName), "0x1000: got '%ls', user default '%ls'\n", Name, UserName);
        Ret = pLCIDToLocaleName(0x1000, NULL, 0, 0);
        ok(Ret == UserRet, "0x1000 size query: returned %d, expected %d\n", Ret, UserRet);
    }
}

/* Well-formed tags without a locale (recorded on Windows Server 2022): IsValidLocaleName is TRUE, GetLocaleInfoEx
   answers with the data of the invariant locale, SNAME is the name given and SENGLISHLANGUAGENAME is
   "Unknown Language (name)"; LCIDToLocaleName maps 0x1000 back to the most recent custom name. Runs after the test
   that expects 0x1000 to be the user default, which holds until the first custom name is used. */
static void Test_CustomLocale(void)
{
    typedef BOOL (WINAPI *PFN_IsValidLocaleName)(LPCWSTR);
    typedef LCID (WINAPI *PFN_LocaleNameToLCID)(LPCWSTR, DWORD);
    typedef int (WINAPI *PFN_LCIDToLocaleName)(LCID, LPWSTR, int, DWORD);
    static const PCWSTR Names[] = { L"x-private", L"und", L"en-US-x-foo", L"iw-IL" };
    static const LCTYPE Plain[] = { LOCALE_SDECIMAL, LOCALE_STHOUSAND, LOCALE_SPARENT, LOCALE_SLIST, LOCALE_SMONTHNAME1,
                                    LOCALE_IDEFAULTANSICODEPAGE, LOCALE_SISO639LANGNAME };
    PFN_IsValidLocaleName pIsValidLocaleName;
    PFN_LocaleNameToLCID pLocaleNameToLCID;
    PFN_LCIDToLocaleName pLCIDToLocaleName;
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    WCHAR Buffer[200], Expected[200], Invariant[200];
    ULONG i, j;
    INT Ret;

    pIsValidLocaleName = (PFN_IsValidLocaleName)GetProcAddress(hKernel32, "IsValidLocaleName");
    pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(hKernel32, "LocaleNameToLCID");
    pLCIDToLocaleName = (PFN_LCIDToLocaleName)GetProcAddress(hKernel32, "LCIDToLocaleName");
    if (!pIsValidLocaleName || !pLocaleNameToLCID || !pLCIDToLocaleName || !pGetLocaleInfoEx)
    {
        hKernel32 = LoadLibraryW(L"kernel32_vista.dll");
        if (hKernel32)
        {
            pIsValidLocaleName = (PFN_IsValidLocaleName)GetProcAddress(hKernel32, "IsValidLocaleName");
            pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(hKernel32, "LocaleNameToLCID");
            pLCIDToLocaleName = (PFN_LCIDToLocaleName)GetProcAddress(hKernel32, "LCIDToLocaleName");
            pGetLocaleInfoEx = (FN_GetLocaleInfoEx *)GetProcAddress(hKernel32, "GetLocaleInfoEx");
        }
    }
    if (!pIsValidLocaleName || !pLocaleNameToLCID || !pLCIDToLocaleName || !pGetLocaleInfoEx)
    {
        skip("locale name functions not found\n");
        return;
    }

    for (i = 0; i < _countof(Names); i++)
    {
        ok(pIsValidLocaleName(Names[i]), "%ls: IsValidLocaleName is FALSE\n", Names[i]);
        ok(pLocaleNameToLCID(Names[i], 0) == 0x1000, "%ls: LocaleNameToLCID is not 0x1000\n", Names[i]);

        Ret = pGetLocaleInfoEx(Names[i], LOCALE_SNAME, Buffer, _countof(Buffer));
        ok(Ret == (INT)wcslen(Names[i]) + 1 && !wcscmp(Buffer, Names[i]), "%ls: SNAME returned %d '%ls'\n", Names[i], Ret, Buffer);
        Ret = pGetLocaleInfoEx(Names[i], LOCALE_SNAME | LOCALE_NOUSEROVERRIDE, Buffer, _countof(Buffer));
        ok(Ret == (INT)wcslen(Names[i]) + 1 && !wcscmp(Buffer, Names[i]), "%ls: SNAME (no override) returned %d '%ls'\n", Names[i], Ret, Buffer);
        Ret = pGetLocaleInfoEx(Names[i], LOCALE_SNAME, NULL, 0);
        ok(Ret == (INT)wcslen(Names[i]) + 1, "%ls: SNAME size query returned %d\n", Names[i], Ret);
        SetLastError(0xdeadbeef);
        Ret = pGetLocaleInfoEx(Names[i], LOCALE_SNAME, Buffer, 1);
        ok(Ret == 0 && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%ls: SNAME in 1 character returned %d, error %lu\n", Names[i], Ret, GetLastError());

        wcscpy(Expected, L"Unknown Language (");
        wcscat(Expected, Names[i]);
        wcscat(Expected, L")");
        Ret = pGetLocaleInfoEx(Names[i], LOCALE_SENGLISHLANGUAGENAME, Buffer, _countof(Buffer));
        ok(Ret == (INT)wcslen(Expected) + 1 && !wcscmp(Buffer, Expected), "%ls: SENGLISHLANGUAGENAME returned %d '%ls'\n", Names[i], Ret, Buffer);

        for (j = 0; j < _countof(Plain); j++)
        {
            INT RetInv = GetLocaleInfoW(LOCALE_INVARIANT, Plain[j], Invariant, _countof(Invariant));

            Ret = pGetLocaleInfoEx(Names[i], Plain[j], Buffer, _countof(Buffer));
            ok(Ret == RetInv && !wcscmp(Buffer, Invariant), "%ls: type 0x%lx returned %d '%ls', invariant %d '%ls'\n",
               Names[i], (ULONG)Plain[j], Ret, Buffer, RetInv, Invariant);
        }

        /* the most recent custom name of the process */
        ok(pLocaleNameToLCID(Names[i], 0) == 0x1000, "%ls: not 0x1000\n", Names[i]);
        Ret = pLCIDToLocaleName(0x1000, Buffer, _countof(Buffer), 0);
        ok(Ret == (INT)wcslen(Names[i]) + 1 && !wcscmp(Buffer, Names[i]), "0x1000 after %ls: returned %d '%ls'\n", Names[i], Ret, Buffer);
    }

    /* names the grammar refuses are not valid */
    ok(!pIsValidLocaleName(L"xx-invalid"), "xx-invalid is valid\n");
    ok(!pIsValidLocaleName(L"de_phoneb"), "de_phoneb is valid\n");
    SetLastError(0xdeadbeef);
    Ret = pGetLocaleInfoEx(L"xx-invalid", LOCALE_SNAME, Buffer, _countof(Buffer));
    ok(Ret == 0 && GetLastError() == ERROR_INVALID_PARAMETER, "xx-invalid: returned %d, error %lu\n", Ret, GetLastError());
}

/* Names of the locale table that have no locale data of their own: GetLocaleInfoEx answers with the name and the parent
   of the name and the data of the primary language (the data of Windows itself for these names is to be verified on the
   Windows reference). The LCIDs are those of the table ([MS-LCID]). */
static void Test_NamesWithoutOwnData(void)
{
    typedef LCID (WINAPI *PFN_LocaleNameToLCID)(LPCWSTR, DWORD);
    typedef BOOL (WINAPI *PFN_IsValidLocaleName)(LPCWSTR);
    static const struct { PCWSTR Name; LCID Lcid; PCWSTR Parent; } Rows[] =
    {
        { L"es-419", 0x580a, L"es" },
        { L"fr-029", 0x1c0c, L"fr" },
        { L"en-ID",  0x3809, L"en" },
    };
    static const LCTYPE Types[] = { LOCALE_SDECIMAL, LOCALE_SENGLISHLANGUAGENAME, LOCALE_SISO639LANGNAME, LOCALE_STHOUSAND,
                                    LOCALE_SMONTHNAME1, LOCALE_IDEFAULTANSICODEPAGE };
    PFN_LocaleNameToLCID pLocaleNameToLCID;
    PFN_IsValidLocaleName pIsValidLocaleName;
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    WCHAR Buffer[200], Parent[200];
    ULONG i, j;
    INT Ret, RetParent;
    LCID Lcid;

    pLocaleNameToLCID = (PFN_LocaleNameToLCID)GetProcAddress(hKernel32, "LocaleNameToLCID");
    pIsValidLocaleName = (PFN_IsValidLocaleName)GetProcAddress(hKernel32, "IsValidLocaleName");
    if (!pLocaleNameToLCID || !pIsValidLocaleName || !pGetLocaleInfoEx)
    {
        skip("locale name functions not found\n");
        return;
    }

    for (i = 0; i < _countof(Rows); i++)
    {
        Lcid = pLocaleNameToLCID(Rows[i].Name, 0);
        ok(Lcid == Rows[i].Lcid, "%ls: LocaleNameToLCID returned 0x%lx, expected 0x%lx\n", Rows[i].Name, Lcid, Rows[i].Lcid);
        ok(pIsValidLocaleName(Rows[i].Name), "%ls: IsValidLocaleName is FALSE\n", Rows[i].Name);

        Ret = pGetLocaleInfoEx(Rows[i].Name, LOCALE_SNAME, Buffer, _countof(Buffer));
        ok(Ret == (INT)wcslen(Rows[i].Name) + 1 && !wcscmp(Buffer, Rows[i].Name), "%ls: SNAME returned %d '%ls'\n", Rows[i].Name, Ret, Buffer);
        Ret = pGetLocaleInfoEx(Rows[i].Name, LOCALE_SPARENT | LOCALE_NOUSEROVERRIDE, Buffer, _countof(Buffer));
        ok(Ret == (INT)wcslen(Rows[i].Parent) + 1 && !wcscmp(Buffer, Rows[i].Parent), "%ls: SPARENT returned %d '%ls'\n", Rows[i].Name, Ret, Buffer);

        for (j = 0; j < _countof(Types); j++)
        {
            Buffer[0] = Parent[0] = 0;
            Ret = pGetLocaleInfoEx(Rows[i].Name, Types[j], Buffer, _countof(Buffer));
            RetParent = pGetLocaleInfoEx(Rows[i].Parent, Types[j], Parent, _countof(Parent));
            ok(Ret > 0 && Ret == RetParent && !wcscmp(Buffer, Parent), "%ls: type 0x%lx returned %d '%ls', the parent %d '%ls'\n",
               Rows[i].Name, (ULONG)Types[j], Ret, Buffer, RetParent, Parent);
        }
    }
}

/* A named locale without an LCID: the country is the one of the region of its name (CLDR), so that the C runtime finds
   "English_Austria" and does not take "Invariant Country" */
static void Test_NamedLocaleCountry(void)
{
    static const struct { PCWSTR Name; PCWSTR Country; } Rows[] =
    {
        { L"en-AT", L"Austria" }, { L"de-AT", L"Austria" }, { L"eo", L"World" }, { L"aa-DJ", L"Djibouti" }, { L"en-150", L"Europe" },
    };
    WCHAR Buffer[100];
    ULONG i;

    if (!pGetLocaleInfoEx)
        return;
    for (i = 0; i < _countof(Rows); i++)
    {
        INT Ret = pGetLocaleInfoEx(Rows[i].Name, LOCALE_SENGLISHCOUNTRYNAME, Buffer, _countof(Buffer));

        ok(Ret == (INT)wcslen(Rows[i].Country) + 1 && !wcscmp(Buffer, Rows[i].Country), "%ls: SENGLISHCOUNTRYNAME returned %d '%ls'\n",
           Rows[i].Name, Ret, Buffer);
    }
}

#undef GetLocaleInfo
START_TEST(GetLocaleInfo)
{
    Test_GetLocaleInfoEx();
    Test_FontSignatureAndCustomLcid();
    Test_CustomLocale();
    Test_NamesWithoutOwnData();
    Test_NamedLocaleCountry();
}
