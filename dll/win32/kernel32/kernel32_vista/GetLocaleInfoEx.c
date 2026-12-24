/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Implementation of GetLocaleInfoEx (taken from wine-locale.c)
 * COPYRIGHT:   Copyright 1995 Martin von Loewis
 *              Copyright 1998 David Lee Lambert
 *              Copyright 2000 Julio César Gázquez
 *              Copyright 2002 Alexandre Julliard for CodeWeavers
 */

#include "k32_vista.h"
#include "enumerated_names.h"
#include <winnls.h>

#define NDEBUG
#include <debug.h>

/* A text as the result of the call */
static INT
ReturnText(const WCHAR *text, LPWSTR buffer, INT len)
{
    INT count = (INT)strlenW(text) + 1;

    if (!len) return count;
    if (len < count)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    memcpy(buffer, text, count * sizeof(WCHAR));
    return count;
}

/* LOCALE_ILANGUAGE | LOCALE_RETURN_NUMBER as the result of the call */
static INT
ReturnLanguageId(LANGID id, LPWSTR buffer, INT len)
{
    DWORD value = id;
    INT count = sizeof(value) / sizeof(WCHAR);

    if (!len) return count;
    if (len < count)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    memcpy(buffer, &value, sizeof(value));
    return count;
}

/* Whether GetLocaleInfoW has data for the LCID (its own, or the one of its primary language) */
static BOOL
HasData(LCID lcid)
{
    WCHAR probe[16];
    DWORD error = GetLastError();
    BOOL ret = GetLocaleInfoW(lcid, LOCALE_SENGLISHLANGUAGENAME | LOCALE_NOUSEROVERRIDE, probe, _countof(probe)) ||
               GetLastError() == ERROR_INSUFFICIENT_BUFFER;

    SetLastError(error);
    return ret;
}

/*
 * A locale that EnumSystemLocalesEx lists but kernel32 has no locale data for: a name without an LCID of its own (aa-DJ,
 * en-AT, ar-001, ...) or a name of the table without data (arn-CL, ...). The name, the English language name, the
 * parent and LOCALE_ILANGUAGE are its own; everything else is the data of the first parent of the name that has some
 * (the chain ResolveLocaleName follows: en-AT, en, which resolves to en-US), the invariant data if there is none.
 */
static INT
GetNamedLocaleInfo(const BASEP_ENUM_LOCALE *entry, LCID lcid, LCTYPE info, LPWSTR buffer, INT len)
{
    WCHAR name[LOCALE_NAME_MAX_LENGTH], text[LOCALE_NAME_MAX_LENGTH];
    ULONG i, count;

    for (i = 0; entry->Name[i]; i++) name[i] = (UCHAR)entry->Name[i];
    name[i] = 0;
    count = i;

    switch (info & ~LOCALE_NOUSEROVERRIDE)
    {
    case LOCALE_SNAME:
        return ReturnText(name, buffer, len);
    case LOCALE_SENGLISHLANGUAGENAME:
        return ReturnText(BasepEnumeratedEnglishName(entry->English), buffer, len);
    case LOCALE_SENGLISHCOUNTRYNAME:
    case LOCALE_SCOUNTRY:
        /* the country of the region of the name ("Austria" for en-AT, "World" for eo-001) */
        if (entry->Country != 0xffff)
            return ReturnText(BasepEnumeratedEnglishName(entry->Country), buffer, len);
        break;
    case LOCALE_SPARENT:
        for (i = count; i > 0 && name[i - 1] != '-' && name[i - 1] != '_'; i--) {}
        name[i > 0 ? i - 1 : 0] = 0;
        return ReturnText(name, buffer, len);
    case LOCALE_ILANGUAGE:
        /* a name without an LCID of its own has the language id of the custom locales */
        if (entry->Custom)
        {
            static const WCHAR custom[] = {'1','0','0','0',0};
            return ReturnText(custom, buffer, len);
        }
        break;
    }

    /* the names of the table that have some data (that of the primary language) */
    if (!entry->Custom && HasData(lcid))
        return GetLocaleInfoW(lcid, info, buffer, len);

    for (i = count; i > 0; i--)
    {
        if (name[i - 1] != '-' && name[i - 1] != '_') continue;
        lstrcpynW(text, name, (int)i);   /* the name without the subtag */
        {
            LCID parent = BasepLocaleNameToLcidNoCustom(text, 0);

            if (parent && HasData(parent))
                return GetLocaleInfoW(parent, info, buffer, len);
        }
    }
    return GetLocaleInfoW(LOCALE_INVARIANT, info, buffer, len);
}

/******************************************************************************
 *           GetLocaleInfoEx (KERNEL32.@)
 */
INT WINAPI GetLocaleInfoEx(LPCWSTR locale, LCTYPE info, LPWSTR buffer, INT len)
{
    LCID lcid = LocaleNameToLCID(locale, 0);
    const BASEP_ENUM_LOCALE *entry = (locale && locale[0]) ? BasepFindEnumeratedLocale(locale) : NULL;

    DPRINT("%s, lcid=0x%x, 0x%x\n", debugstr_w(locale), lcid, info);

    if (!lcid) return 0;

    /* The language id as a number belongs to the name, not to the data that answers for it: a name the table does not
       list has that of the custom locales, and the pseudo locale qps-ploc, which has no data, that of its LCID */
    if (locale && locale[0] && (info & ~LOCALE_NOUSEROVERRIDE) == (LOCALE_ILANGUAGE | LOCALE_RETURN_NUMBER) &&
        ((lcid == LOCALE_CUSTOM_UNSPECIFIED && !entry) || lcid == 0x0501 /* qps-ploc */))
    {
        return ReturnLanguageId(LANGIDFROMLCID(lcid), buffer, len);
    }

    /* The name of a listed locale is its spelling in the table (a neutral name keeps its name, an alternate sort has it);
       an alias gives the name of the locale it stands for ("ckb-IQ" is "ku-Arab-IQ") */
    if ((info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SNAME && locale && locale[0])
    {
        const BASEP_ENUM_LOCALE *named = entry;

        if (!named && BasepLocaleNameAlias(locale))
            named = BasepFindEnumeratedLocale(BasepLocaleNameAlias(locale));
        if (named)
        {
            WCHAR name[LOCALE_NAME_MAX_LENGTH];
            ULONG i;

            for (i = 0; named->Name[i]; i++) name[i] = (UCHAR)named->Name[i];
            name[i] = 0;
            return ReturnText(name, buffer, len);
        }
        /* a locale of the table that has no data at all (the pseudo-locales): its name as given */
        if (lcid != LOCALE_CUSTOM_UNSPECIFIED && !HasData(lcid))
            return ReturnText(locale, buffer, len);
    }

    /* the name of an alternate sort that was asked for by another spelling ("de-DE-u-co-phonebk") */
    if (!entry && lcid >> 16 && lcid != LOCALE_CUSTOM_UNSPECIFIED && (info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SNAME)
    {
        WCHAR name[LOCALE_NAME_MAX_LENGTH];

        if (LCIDToLocaleName(lcid, name, _countof(name), 0))
            return ReturnText(name, buffer, len);
    }

    /* A name that EnumSystemLocalesEx lists and that has no data of its own */
    if (entry && (entry->Custom || !HasData(lcid)))
        return GetNamedLocaleInfo(entry, lcid, info, buffer, len);

    /* A well-formed tag without a locale (LOCALE_CUSTOM_UNSPECIFIED): the data of the invariant locale, with the name
       given as SNAME and "Unknown Language (name)" as SENGLISHLANGUAGENAME (recorded on Windows Server 2022) */
    if (lcid == LOCALE_CUSTOM_UNSPECIFIED && locale && locale[0])
    {
        static const WCHAR unknown[] = {'U','n','k','n','o','w','n',' ','L','a','n','g','u','a','g','e',' ','(',0};
        WCHAR text[LOCALE_NAME_MAX_LENGTH + 20];
        SIZE_T count;

        switch (info & ~LOCALE_NOUSEROVERRIDE)
        {
        case LOCALE_SNAME:
            BasepCanonicalLocaleName(locale, text);
            break;
        case LOCALE_SENGLISHLANGUAGENAME:
            strcpyW(text, unknown);
            count = strlenW(text);
            BasepCanonicalLocaleName(locale, text + count);
            count += strlenW(text + count);
            text[count] = ')';
            text[count + 1] = 0;
            break;
        default:
            return GetLocaleInfoW(LOCALE_INVARIANT, info, buffer, len);
        }
        return ReturnText(text, buffer, len);
    }

    /* A locale of the table without data of its own (es-419, fr-029, en-ID, ...): GetLocaleInfoW answers with the data
       of its primary language, but the name and the parent are its own */
    if (locale && locale[0] &&
        ((info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SNAME || (info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SPARENT) &&
        !BasepLocaleHasOwnData(LANGIDFROMLCID(lcid)) && HasData(lcid))
    {
        WCHAR text[LOCALE_NAME_MAX_LENGTH];
        SIZE_T i;

        lstrcpynW(text, locale, LOCALE_NAME_MAX_LENGTH);
        if ((info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SPARENT)
        {
            /* the name without its last subtag, "" for a name of one subtag */
            for (i = strlenW(text); i > 0 && text[i - 1] != '-' && text[i - 1] != '_'; i--) {}
            text[i > 0 ? i - 1 : 0] = 0;
        }
        return ReturnText(text, buffer, len);
    }

    /* The invariant locale has no parent */
    if (locale && !locale[0] && (info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SPARENT)
    {
        if (len) buffer[0] = 0;
        return 1;
    }

    /* special handling for neutral locale names; the LCID of a neutral name is that of its default specific
       locale, and LOCALE_NOUSEROVERRIDE must not send the name and the parent to that one */
    if (locale && strlenW(locale) == 2)
    {
        switch (info & ~LOCALE_NOUSEROVERRIDE)
        {
        case LOCALE_SNAME:
            if (len && len < 3)
            {
                SetLastError(ERROR_INSUFFICIENT_BUFFER);
                return 0;
            }
            if (len) strcpyW(buffer, locale);
            return 3;
        case LOCALE_SPARENT:
            if (len) buffer[0] = 0;
            return 1;
        }
    }

    return GetLocaleInfoW(lcid, info, buffer, len);
}
