/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Names stored in archives, joined to a destination folder
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * Whether a stored name, joined to a folder, can name something outside of it: a drive prefix, or a
 * component that path normalisation takes as the parent (two dots, with nothing but dots and spaces
 * after them). Leading separators are the caller's to remove or to keep under the folder; a drive
 * behind them counts, because it is at the front once they are removed.
 */
static __inline BOOL ArchiveNameLeavesFolder(const WCHAR *Name)
{
    const WCHAR *p = Name;

    while (*p == L'\\' || *p == L'/')
        p++;

    if (p[0] && p[1] == L':')
        return TRUE;

    while (*p)
    {
        if (p[0] == L'.' && p[1] == L'.')
        {
            const WCHAR *q = p + 2;

            while (*q == L'.' || *q == L' ')
                q++;
            if (!*q || *q == L'\\' || *q == L'/')
                return TRUE;
        }
        while (*p && *p != L'\\' && *p != L'/')
            p++;
        while (*p == L'\\' || *p == L'/')
            p++;
    }
    return FALSE;
}
