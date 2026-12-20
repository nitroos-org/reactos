/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test a display mode change when the new device's DirectDraw state cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A mode change creates a new device (PDEV) for the display driver; the Debug-only escape 0x7FFE4444 of win32k makes
 * the allocation of the DirectDraw state of the next device the calling thread creates fail. Such a mode change must
 * fail and leave the current mode, and the next mode changes must work. Before the fix the device was created without
 * that state and enabling DirectDraw on it read through NULL (a kernel stop). Skips without the escape (Release
 * builds) and without a second mode of the current colour depth.
 */

#include "precomp.h"
#include <dbgescape.h>

/* Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_PDEV_DDGLOBAL in win32ss/gdi/eng/pdevobj.h */
#define ESCAPE_FAIL_PDEV_DDGLOBAL 0x7FFE4444
/* the same for enabling DirectDraw on the new device, after the driver enabled it (GDI_DBG_ESCAPE_FAIL_PDEV_DDENABLE) */
#define ESCAPE_FAIL_PDEV_DDENABLE 0x7FFE4445
/* the sum of the reference counts of the loaded display drivers (GDI_DBG_ESCAPE_LDEV_REFS) */
#define ESCAPE_LDEV_REFS 0x7FFE4C52
#define ROUNDS 3

static INT
ArmFailure(DWORD Escape, LONG lArm)
{
    return ExtEscape(NULL, Escape, sizeof(lArm), (LPCSTR)&lArm, 0, NULL);
}

static INT
DriverRefs(void)
{
    return ExtEscape(NULL, ESCAPE_LDEV_REFS, 0, NULL, 0, NULL);
}

static BOOL
IsCurrent(const DEVMODEW *Mode)
{
    DEVMODEW Now = { 0 };

    Now.dmSize = sizeof(Now);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Now))
        return FALSE;
    return Now.dmPelsWidth == Mode->dmPelsWidth && Now.dmPelsHeight == Mode->dmPelsHeight &&
           Now.dmBitsPerPel == Mode->dmBitsPerPel;
}

static LONG
SetMode(const DEVMODEW *Mode)
{
    DEVMODEW dm = { 0 };

    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    dm.dmPelsWidth = Mode->dmPelsWidth;
    dm.dmPelsHeight = Mode->dmPelsHeight;
    dm.dmBitsPerPel = Mode->dmBitsPerPel;
    return ChangeDisplaySettingsExW(NULL, &dm, NULL, 0, NULL);
}

START_TEST(ModeChangeDdGlobalFailure)
{
    DEVMODEW Cur = { 0 }, Other = { 0 }, dm;
    DWORD i;
    BOOL Found = FALSE;
    LONG lRet;
    INT iRet;
    ULONG Round;
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    /* "global" or "enable" as the second argument runs only the rounds of that failure */
    ULONG RoundsGlobal = (argc >= 3 && !strcmp(argv[2], "enable")) ? 0 : ROUNDS;
    ULONG RoundsEnable = (argc >= 3 && !strcmp(argv[2], "global")) ? 0 : ROUNDS;

    if (!EnableDebugEscapePrivilege())
    {
        skip("SeDebugPrivilege is not held\n");
        return;
    }

    Cur.dmSize = sizeof(Cur);
    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Cur), "EnumDisplaySettingsW failed: %lu\n", GetLastError());
    for (i = 0; !Found; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsW(NULL, i, &dm))
            break;
        if (dm.dmBitsPerPel == Cur.dmBitsPerPel &&
            (dm.dmPelsWidth != Cur.dmPelsWidth || dm.dmPelsHeight != Cur.dmPelsHeight))
        {
            Other = dm;
            Found = TRUE;
        }
    }
    if (!Found)
    {
        skip("No second mode of %lu bits per pixel\n", Cur.dmBitsPerPel);
        return;
    }

    iRet = ArmFailure(ESCAPE_FAIL_PDEV_DDGLOBAL, -1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No DirectDraw state failure injection (not a Debug build of win32k): %d\n", iRet);
        return;
    }

    /* The failed device creation gives back everything it took, among it the reference to the display driver that
       the load of the driver for the new device added: the count is the same after every failed mode change. */
    for (Round = 0; Round < RoundsGlobal; Round++)
    {
        INT RefsBefore = DriverRefs(), RefsAfter;

        ok(RefsBefore > 0, "round %lu: no driver reference count: %d\n", Round, RefsBefore);
        ok(ArmFailure(ESCAPE_FAIL_PDEV_DDGLOBAL, 0) == 1, "round %lu: arming failed\n", Round);
        lRet = SetMode(&Other);
        ok(ArmFailure(ESCAPE_FAIL_PDEV_DDGLOBAL, -1) == 2, "round %lu: no failure was injected\n", Round);
        ok(lRet != DISP_CHANGE_SUCCESSFUL, "round %lu: the mode change succeeded\n", Round);
        ok(IsCurrent(&Cur), "round %lu: the mode is not the one before\n", Round);
        RefsAfter = DriverRefs();
        ok(RefsAfter == RefsBefore, "round %lu: driver references %d before, %d after the failed mode change\n",
           Round, RefsBefore, RefsAfter);
    }

    /* The device can also fail after the driver enabled it: it is released once, and the driver with it */
    iRet = ArmFailure(ESCAPE_FAIL_PDEV_DDENABLE, -1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No DirectDraw enable failure injection: %d\n", iRet);
    }
    else
    {
        for (Round = 0; Round < RoundsEnable; Round++)
        {
            INT RefsBefore = DriverRefs(), RefsAfter;

            ok(ArmFailure(ESCAPE_FAIL_PDEV_DDENABLE, 0) == 1, "round %lu: arming failed\n", Round);
            lRet = SetMode(&Other);
            ok(ArmFailure(ESCAPE_FAIL_PDEV_DDENABLE, -1) == 2, "round %lu: no failure was injected\n", Round);
            ok(lRet != DISP_CHANGE_SUCCESSFUL, "round %lu: the mode change succeeded\n", Round);
            ok(IsCurrent(&Cur), "round %lu: the mode is not the one before\n", Round);
            RefsAfter = DriverRefs();
            ok(RefsAfter == RefsBefore, "round %lu: driver references %d before, %d after the failed mode change\n",
               Round, RefsBefore, RefsAfter);
        }
    }

    /* Without a failure */
    lRet = SetMode(&Other);
    ok(lRet == DISP_CHANGE_SUCCESSFUL, "mode change to %lux%lu: %ld\n", Other.dmPelsWidth, Other.dmPelsHeight, lRet);
    ok(IsCurrent(&Other), "the new mode is not the current one\n");
    lRet = SetMode(&Cur);
    ok(lRet == DISP_CHANGE_SUCCESSFUL, "mode change back to %lux%lu: %ld\n", Cur.dmPelsWidth, Cur.dmPelsHeight, lRet);
    ok(IsCurrent(&Cur), "the first mode is not the current one\n");
}
