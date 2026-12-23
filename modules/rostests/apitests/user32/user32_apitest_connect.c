/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helper for the ProcessConnectTerminate and StartupDesktopAccess tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>

/* "loadloop N": loads user32 N times on a desktop that refuses it; the exit code is the growth of the process's
   handle count (0x10000 is added when user32 loaded) */
static int LoadLoop(int Count)
{
    DWORD Before = 0, After = 0;
    int i, Loaded = 0;
    HMODULE Module;

    /* the first attempt can make handles that stay, whatever the result (e.g. the loader's own) */
    Module = LoadLibraryW(L"user32.dll");
    if (Module)
        return 0x10000;
    GetProcessHandleCount(GetCurrentProcess(), &Before);
    for (i = 0; i < Count; i++)
    {
        Module = LoadLibraryW(L"user32.dll");
        if (Module)
            Loaded = 1;
    }
    GetProcessHandleCount(GetCurrentProcess(), &After);
    return (Loaded ? 0x10000 : 0) + (After > Before ? (int)(After - Before) : 0);
}

/* Imports no user32, so its first win32k call is the one in loading user32 */
int wmain(int argc, WCHAR **argv)
{
    HANDLE Started, Connected;

    if (argc == 3 && !wcscmp(argv[1], L"loadloop"))
        return LoadLoop(_wtoi(argv[2]));
    if (argc < 3)
        return 1;
    Started = (HANDLE)(ULONG_PTR)_wcstoui64(argv[1], NULL, 16);
    Connected = (HANDLE)(ULONG_PTR)_wcstoui64(argv[2], NULL, 16);

    SetEvent(Started);
    if (!LoadLibraryW(L"user32.dll"))
        return 2;
    SetEvent(Connected);
    Sleep(60000);
    return 3;
}
