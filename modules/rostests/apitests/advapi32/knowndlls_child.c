/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The process of the KnownDllsRestricted test: imports kernel32 only and has no C runtime, so it starts on a
 *              token that may read nothing but the known DLLs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Command line: the program name and a DLL name. The exit code is 0 when LoadLibraryA loaded the DLL, otherwise the
 * error it set.
 */

#include <windef.h>
#include <winbase.h>

VOID WINAPI ChildEntry(VOID)
{
    PSTR p = GetCommandLineA();

    /* skip the program name */
    if (*p == '"')
    {
        p++;
        while (*p && *p != '"') p++;
        if (*p) p++;
    }
    else
        while (*p && *p != ' ') p++;
    while (*p == ' ') p++;

    ExitProcess(LoadLibraryA(p) ? 0 : GetLastError());
}
