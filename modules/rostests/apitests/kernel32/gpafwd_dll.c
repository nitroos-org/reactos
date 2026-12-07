/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helper DLL for GetProcAddressLoaderLock: the target of a forwarder of gpablock_dll.dll that is not loaded
 *              until the forwarder is resolved
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

LONG WINAPI GpaFwdTarget(VOID)
{
    return 0x4750;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    return TRUE;
}
