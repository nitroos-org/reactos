/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     GetPath() converts the points of the path with the mapping and the world transform that the DC has now
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A path of MoveToEx(20, 20) and LineTo(60, 50) comes back from GetPath as (20,20) and (60,50) under the mapping it was made with
 * (measured on Windows 10: the entries of an AngleArc path in MM_TEXT, after other mappings had been used on the same DC, start
 * at the logical point that MoveToEx was given). The transform from the device to the logical space is recalculated on demand:
 * after the mapping or the world transform was changed, GetPath used the one that the last conversion had left.
 */

#include "precomp.h"

static void Check(HDC hdc, const char *what)
{
    POINT pt[8];
    BYTE ty[8];
    int n;

    ok(BeginPath(hdc), "%s: BeginPath failed\n", what);
    MoveToEx(hdc, 20, 20, NULL);
    LineTo(hdc, 60, 50);
    ok(EndPath(hdc), "%s: EndPath failed\n", what);
    n = GetPath(hdc, pt, ty, ARRAYSIZE(pt));
    ok(n == 2, "%s: GetPath gave %d entries\n", what, n);
    if (n == 2)
    {
        ok(pt[0].x == 20 && pt[0].y == 20 && ty[0] == PT_MOVETO, "%s: first entry (%ld,%ld) type %x\n", what, pt[0].x, pt[0].y, ty[0]);
        ok(pt[1].x == 60 && pt[1].y == 50 && ty[1] == PT_LINETO, "%s: second entry (%ld,%ld) type %x\n", what, pt[1].x, pt[1].y, ty[1]);
    }
    AbortPath(hdc);
}

START_TEST(GetPathMapping)
{
    HDC hdc = CreateCompatibleDC(NULL);
    POINT pt = { 100, 100 };
    XFORM xf = { 2.0f, 0.0f, 0.0f, 2.0f, 5.0f, 7.0f };

    if (!hdc)
    {
        skip("no DC\n");
        return;
    }

    /* the mapping of an earlier conversion, then MM_TEXT */
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 1, 1, NULL);
    SetViewportExtEx(hdc, 3, 3, NULL);
    DPtoLP(hdc, &pt, 1);
    SetMapMode(hdc, MM_TEXT);
    Check(hdc, "MM_TEXT after MM_ANISOTROPIC");

    /* and the other way round */
    DPtoLP(hdc, &pt, 1);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 1, 1, NULL);
    SetViewportExtEx(hdc, 3, 3, NULL);
    Check(hdc, "MM_ANISOTROPIC after MM_TEXT");

    /* the origin of the viewport */
    DPtoLP(hdc, &pt, 1);
    SetViewportOrgEx(hdc, 11, 13, NULL);
    Check(hdc, "viewport origin changed");

    /* the world transform */
    SetMapMode(hdc, MM_TEXT);
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SetGraphicsMode(hdc, GM_ADVANCED);
    ok(SetWorldTransform(hdc, &xf), "SetWorldTransform failed\n");
    DPtoLP(hdc, &pt, 1);
    ok(ModifyWorldTransform(hdc, NULL, MWT_IDENTITY), "ModifyWorldTransform failed\n");
    Check(hdc, "identity after a world transform");
    DPtoLP(hdc, &pt, 1);
    ok(SetWorldTransform(hdc, &xf), "SetWorldTransform failed\n");
    Check(hdc, "world transform after identity");

    DeleteDC(hdc);
}
