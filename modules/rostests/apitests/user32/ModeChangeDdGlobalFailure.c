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

/* Debug builds of win32k only, see GDI_DBG_ESCAPE_FAIL_PDEV_DDGLOBAL in win32ss/gdi/eng/pdevobj.h */
#define ESCAPE_FAIL_PDEV_DDGLOBAL 0x7FFE4444
#define ROUNDS 3

static INT
ArmFailure(LONG lArm)
{
    return ExtEscape(NULL, ESCAPE_FAIL_PDEV_DDGLOBAL, sizeof(lArm), (LPCSTR)&lArm, 0, NULL);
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

    iRet = ArmFailure(-1);
    if (iRet != 1 && iRet != 2)
    {
        skip("No DirectDraw state failure injection (not a Debug build of win32k): %d\n", iRet);
        return;
    }

    for (Round = 0; Round < ROUNDS; Round++)
    {
        ok(ArmFailure(0) == 1, "round %lu: arming failed\n", Round);
        lRet = SetMode(&Other);
        ok(ArmFailure(-1) == 2, "round %lu: no failure was injected\n", Round);
        ok(lRet != DISP_CHANGE_SUCCESSFUL, "round %lu: the mode change succeeded\n", Round);
        ok(IsCurrent(&Cur), "round %lu: the mode is not the one before\n", Round);
    }

    /* Without a failure */
    lRet = SetMode(&Other);
    ok(lRet == DISP_CHANGE_SUCCESSFUL, "mode change to %lux%lu: %ld\n", Other.dmPelsWidth, Other.dmPelsHeight, lRet);
    ok(IsCurrent(&Other), "the new mode is not the current one\n");
    lRet = SetMode(&Cur);
    ok(lRet == DISP_CHANGE_SUCCESSFUL, "mode change back to %lux%lu: %ld\n", Cur.dmPelsWidth, Cur.dmPelsHeight, lRet);
    ok(IsCurrent(&Cur), "the first mode is not the current one\n");
}
