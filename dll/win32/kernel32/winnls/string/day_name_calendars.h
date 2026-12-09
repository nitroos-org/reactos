/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The calendars a locale has day names for
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#pragma once

#include <windef.h>

/* A locale other than Gregorian-only and the calendars it answers day names for (bit n = calendar n) */
typedef struct _NLS_DAY_NAME_CALENDARS
{
    const WCHAR *Name;
    DWORD Calendars;
} NLS_DAY_NAME_CALENDARS;

const NLS_DAY_NAME_CALENDARS *NlsDayNameCalendarTable(ULONG *Count);
