/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The locale names that EnumSystemLocalesEx lists (enumerated_names.c is generated)
 */

#pragma once

#include <windef.h>

#define BASEP_ENUM_NEUTRAL      0x10    /* LOCALE_NEUTRALDATA, with LOCALE_WINDOWS (0x01) */
#define BASEP_ENUM_SPECIFIC     0x20    /* LOCALE_SPECIFICDATA, with LOCALE_WINDOWS (0x01) */
#define BASEP_ENUM_ALTSORT      0x04    /* LOCALE_ALTERNATE_SORTS */

typedef struct _BASEP_ENUM_LOCALE
{
    CHAR Name[16];
    UCHAR Flags;        /* the flags the callback of EnumSystemLocalesEx gets */
    UCHAR Custom;       /* 1: no LCID of its own (LocaleNameToLCID answers LOCALE_CUSTOM_UNSPECIFIED) */
    USHORT Resolve;     /* index of the entry ResolveLocaleName answers, 0xffff: the entry itself */
    USHORT English;     /* index of the English language name */
    ULONG Lcid0;        /* what LocaleNameToLCID answers without LOCALE_ALLOW_NEUTRAL_NAMES (0x1000: no LCID) */
    USHORT Country;     /* index of the English country name (of the region of the name), 0xffff: none */
} BASEP_ENUM_LOCALE;

/* sorted by name, case-insensitive; the first entry is the invariant locale (the empty name) */
extern const BASEP_ENUM_LOCALE BasepEnumeratedLocales[];
extern const ULONG BasepEnumeratedLocaleCount;
const WCHAR *BasepEnumeratedEnglishName(USHORT Index);

/* The entry of a name (case-insensitive), or NULL */
const BASEP_ENUM_LOCALE *
BasepFindEnumeratedLocale(
    _In_ LPCWSTR Name);
