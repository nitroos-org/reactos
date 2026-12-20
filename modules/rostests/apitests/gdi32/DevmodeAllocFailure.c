/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test EnumDisplaySettings when the display mode list cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every EnumDisplaySettings call rebuilds the device's mode list. Each row makes one allocation of that rebuild
 * fail (the buffer for the driver's modes, the per-driver copy, the index): the call must fail cleanly, and the
 * next call must list the same modes as before. Before the fix the first of these failures made win32k copy the
 * driver's modes from a NULL buffer (a kernel stop). Debug builds of win32k only: skips elsewhere.
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_DEVMODE_ALLOC in win32ss/gdi/eng/ldevobj.h */
#define ESCAPE_FAIL_DEVMODE_ALLOC 0x7FFE444D

static INT
ArmDevmodeAllocFailure(LONG lAllowed)
{
    return ExtEscape(NULL, ESCAPE_FAIL_DEVMODE_ALLOC, sizeof(lAllowed), (LPCSTR)&lAllowed, 0, NULL);
}

static DWORD
CountModes(void)
{
    DEVMODEW dm;
    DWORD i;

    for (i = 0; ; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(NULL, i, &dm))
            break;
    }
    return i;
}

START_TEST(DevmodeAllocFailure)
{
    DEVMODEW dm;
    DWORD cModes, cAfter;
    LONG n;
    INT iRet;
    BOOL ret;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    cModes = CountModes();
    ok(cModes > 0, "no display modes\n");

    iRet = ArmDevmodeAllocFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No display mode list failure injection (not a Debug build of win32k): %d\n", iRet);
        return;
    }

    for (n = 0; n < 3; n++)
    {
        ok(ArmDevmodeAllocFailure(n) == 1, "row %ld: arming failed\n", n);
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        ret = EnumDisplaySettingsW(NULL, 0, &dm);
        iRet = ArmDevmodeAllocFailure(-1);
        ok(iRet == 2, "row %ld: the failure was not injected (%d)\n", n, iRet);
        ok(!ret, "row %ld: EnumDisplaySettings succeeded without a mode list\n", n);

        /* The next call builds the list again */
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        ret = EnumDisplaySettingsW(NULL, 0, &dm);
        ok(ret, "row %ld: EnumDisplaySettings failed after the failure: %lu\n", n, GetLastError());
        ok(dm.dmPelsWidth != 0 && dm.dmPelsHeight != 0, "row %ld: empty mode %lux%lu\n", n, dm.dmPelsWidth, dm.dmPelsHeight);
        cAfter = CountModes();
        ok(cAfter == cModes, "row %ld: %lu modes, expected %lu\n", n, cAfter, cModes);
    }

    /* The current settings are still those of the screen */
    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm), "ENUM_CURRENT_SETTINGS failed\n");
    ok(dm.dmPelsWidth == (DWORD)GetSystemMetrics(SM_CXSCREEN), "width %lu, screen %d\n", dm.dmPelsWidth, GetSystemMetrics(SM_CXSCREEN));
}
