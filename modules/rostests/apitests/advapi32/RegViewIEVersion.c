/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Internet Explorer version values of HKLM\SOFTWARE\Microsoft\Internet Explorer in both registry views
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * 32-bit programs read Build, Version and W2kVersion from the 32-bit view (Wow6432Node); Outlook 2010 and Access 2010
 * refuse to start without them. Checked here is this system's own consistency: each of these values that the native
 * view has is in the 32-bit view with the same type and data. No Windows value is asserted. On a system without a
 * 32-bit view both opens reach the same key.
 */

#include <apitest.h>
#include <windows.h>

static LONG ReadValue(REGSAM View, const WCHAR *Name, DWORD *Type, WCHAR *Data, DWORD *Size)
{
    HKEY Key;
    LONG Result;

    Result = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Internet Explorer", 0, KEY_QUERY_VALUE | View,
                           &Key);
    if (Result != ERROR_SUCCESS)
        return Result;
    Result = RegQueryValueExW(Key, Name, NULL, Type, (BYTE *)Data, Size);
    RegCloseKey(Key);
    return Result;
}

START_TEST(RegViewIEVersion)
{
    static const WCHAR *const Names[] = { L"Build", L"Version", L"W2kVersion" };
    WCHAR Native[64], View32[64];
    DWORD NativeType, View32Type, NativeSize, View32Size;
    LONG Result;
    ULONG i, Found = 0;

    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        NativeSize = sizeof(Native);
        Result = ReadValue(KEY_WOW64_64KEY, Names[i], &NativeType, Native, &NativeSize);
        if (Result != ERROR_SUCCESS)
        {
            trace("%ls: not in the native view (%ld)\n", Names[i], Result);
            continue;
        }
        Found++;
        View32Size = sizeof(View32);
        Result = ReadValue(KEY_WOW64_32KEY, Names[i], &View32Type, View32, &View32Size);
        ok(Result == ERROR_SUCCESS, "%ls: not in the 32-bit view (%ld)\n", Names[i], Result);
        if (Result != ERROR_SUCCESS)
            continue;
        ok(View32Type == NativeType, "%ls: type %lu in the 32-bit view, %lu in the native view\n", Names[i],
           View32Type, NativeType);
        ok(View32Size == NativeSize && !memcmp(View32, Native, NativeSize),
           "%ls: \"%.*ls\" in the 32-bit view, \"%.*ls\" in the native view\n", Names[i],
           (int)(View32Size / sizeof(WCHAR)), View32, (int)(NativeSize / sizeof(WCHAR)), Native);
    }
    /* iexplore.inf registers all three in the native view */
    ok(Found == ARRAYSIZE(Names), "%lu of the version values in the native view\n", Found);
}
