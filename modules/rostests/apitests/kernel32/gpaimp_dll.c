/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helper DLL for GetProcAddressLoaderLock: imports the forwarder of gpafwdblk_dll.dll, so that its load
 *              maps gpablock_dll.dll for the forwarder before gpablock_dll's entry point runs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

VOID WINAPI GpaFwdToBlock(VOID);

VOID WINAPI GpaImpCall(VOID)
{
    GpaFwdToBlock();
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    return TRUE;
}
