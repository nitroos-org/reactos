/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Implementation of IsValidLocaleName
 * COPYRIGHT:   Copyright 2025 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

#include "k32_vista.h"
#include <winnls.h>

#define NDEBUG
#include <debug.h>

BOOL
WINAPI
IsValidLocaleName(
    LPCWSTR lpLocaleName)
{
    DWORD error = GetLastError();
    LCID lcid;

    /* no name is no valid name, though LocaleNameToLCID reads it as the user's locale; the name of the system default
       locale gives its LCID, but is no valid name either (recorded) */
    if (!lpLocaleName || _wcsicmp(lpLocaleName, L"!x-sys-default-locale") == 0)
        return FALSE;
    lcid = LocaleNameToLCID(lpLocaleName, LOCALE_ALLOW_NEUTRAL_NAMES);
    /* "not valid" is an answer, not a failure: the last error stays as it was (recorded) */
    SetLastError(error);
    return lcid != 0;
}
