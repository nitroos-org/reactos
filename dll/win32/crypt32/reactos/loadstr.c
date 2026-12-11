/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     String resources of crypt32 without user32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * crypt32 reads its string table at process attach. user32 is delay-loaded, so that a process
 * that cannot initialise user32 (no access to a window station, e.g. a restricted token) can
 * still load crypt32; the strings are read from the resources with kernel32 instead.
 * Same contract as LoadStringW: a string table block holds 16 counted strings; buflen 0 returns
 * a read-only pointer to the string in buffer and its length.
 */

#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>

int CRYPT_LoadStringW(HINSTANCE instance, UINT id, LPWSTR buffer, int buflen)
{
    HRSRC res;
    HGLOBAL mem;
    const WCHAR *p;
    UINT i;
    int len;

    if (!buffer)
        return 0;
    /* RT_STRING = 6 (winuser.h is not included here: the file must not see the LoadStringW of user32) */
    res = FindResourceExW(instance, (LPCWSTR)(ULONG_PTR)6, (LPCWSTR)(ULONG_PTR)((LOWORD(id) >> 4) + 1),
                          MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
    if (!res || !(mem = LoadResource(instance, res)) || !(p = LockResource(mem)))
    {
        if (buflen > 0)
            buffer[0] = 0;
        return 0;
    }
    for (i = 0; i < (id & 0x0f); i++)
        p += *p + 1;
    len = *p;

    if (buflen == 0)
    {
        *(const WCHAR **)buffer = p + 1;
        return len;
    }
    if (buflen < 0)
        return 0;
    if (len > buflen - 1)
        len = buflen - 1;
    memcpy(buffer, p + 1, len * sizeof(WCHAR));
    buffer[len] = 0;
    return len;
}
