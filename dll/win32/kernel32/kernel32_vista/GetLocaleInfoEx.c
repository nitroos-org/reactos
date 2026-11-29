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
#include <winnls.h>

#define NDEBUG
#include <debug.h>

/******************************************************************************
 *           GetLocaleInfoEx (KERNEL32.@)
 */
INT WINAPI GetLocaleInfoEx(LPCWSTR locale, LCTYPE info, LPWSTR buffer, INT len)
{
    LCID lcid = LocaleNameToLCID(locale, 0);

    DPRINT("%s, lcid=0x%x, 0x%x\n", debugstr_w(locale), lcid, info);

    if (!lcid) return 0;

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
            lstrcpynW(text, locale, LOCALE_NAME_MAX_LENGTH);
            break;
        case LOCALE_SENGLISHLANGUAGENAME:
            strcpyW(text, unknown);
            count = strlenW(text);
            lstrcpynW(text + count, locale, LOCALE_NAME_MAX_LENGTH);
            count += strlenW(text + count);
            text[count] = ')';
            text[count + 1] = 0;
            break;
        default:
            return GetLocaleInfoW(LOCALE_INVARIANT, info, buffer, len);
        }
        count = strlenW(text) + 1;
        if (!len) return (INT)count;
        if (len < (INT)count)
        {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        memcpy(buffer, text, count * sizeof(WCHAR));
        return (INT)count;
    }

    /* A locale of the table without data of its own (es-419, fr-029, en-ID, ...): GetLocaleInfoW answers with the data
       of its primary language, but the name and the parent are its own */
    if (locale && locale[0] &&
        ((info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SNAME || (info & ~LOCALE_NOUSEROVERRIDE) == LOCALE_SPARENT) &&
        !BasepLocaleHasOwnData(LANGIDFROMLCID(lcid)))
    {
        WCHAR probe[16];

        if (GetLocaleInfoW(lcid, LOCALE_SENGLISHLANGUAGENAME | LOCALE_NOUSEROVERRIDE, probe, _countof(probe)) ||
            GetLastError() == ERROR_INSUFFICIENT_BUFFER)
        {
            WCHAR text[LOCALE_NAME_MAX_LENGTH];
            SIZE_T count = 0, i;

            switch (info & ~LOCALE_NOUSEROVERRIDE)
            {
            case LOCALE_SNAME:
                lstrcpynW(text, locale, LOCALE_NAME_MAX_LENGTH);
                count = strlenW(text) + 1;
                break;
            case LOCALE_SPARENT:
                /* the name without its last subtag, "" for a name of one subtag */
                lstrcpynW(text, locale, LOCALE_NAME_MAX_LENGTH);
                for (i = strlenW(text); i > 0 && text[i - 1] != '-' && text[i - 1] != '_'; i--) {}
                text[i > 0 ? i - 1 : 0] = 0;
                count = strlenW(text) + 1;
                break;
            }
            if (count)
            {
                if (!len) return (INT)count;
                if (len < (INT)count)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                    return 0;
                }
                memcpy(buffer, text, count * sizeof(WCHAR));
                return (INT)count;
            }
        }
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
