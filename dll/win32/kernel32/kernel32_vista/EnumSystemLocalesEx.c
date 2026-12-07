/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Implementation of EnumSystemLocalesEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The names are the table of enumerated_names.c (names and flags as the reference lists them, see
 * sdk/tools/nlsgen/gen_enumerated_names.py): the locales with data, the locales whose data is that of a parent, the
 * names without an LCID of their own and the alternate sorts.
 */

#include "k32_vista.h"
#include "enumerated_names.h"

/******************************************************************************
 *           EnumSystemLocalesEx  (KERNEL32.@)
 */
BOOL WINAPI EnumSystemLocalesEx( LOCALE_ENUMPROCEX proc, DWORD flags, LPARAM lparam, LPVOID reserved )
{
    ULONG i;

    if (reserved)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    /* LOCALE_REPLACEMENT and unknown flags are refused (recorded) */
    if (flags & ~(LOCALE_WINDOWS | LOCALE_SUPPLEMENTAL | LOCALE_ALTERNATE_SORTS | LOCALE_NEUTRALDATA | LOCALE_SPECIFICDATA))
    {
        SetLastError( ERROR_INVALID_FLAGS );
        return FALSE;
    }
    if (!proc)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }

    for (i = 0; i < BasepEnumeratedLocaleCount; i++)
    {
        const BASEP_ENUM_LOCALE *Entry = &BasepEnumeratedLocales[i];
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];
        DWORD Match = Entry->Flags;
        ULONG j;

        /* the invariant locale is listed with the neutral locales, not with the specific ones */
        if (!Entry->Name[0])
            Match = LOCALE_WINDOWS | LOCALE_NEUTRALDATA;
        if (flags && !(flags & Match))
            continue;
        for (j = 0; Entry->Name[j]; j++)
            Name[j] = (UCHAR)Entry->Name[j];
        Name[j] = UNICODE_NULL;
        if (!proc( Name, Entry->Flags, lparam ))
            break;
    }
    return TRUE;
}
