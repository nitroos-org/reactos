/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The points that Polyline, PolyPolyline and the other point lists store in a path use the mapping the DC has now
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A path made of a list of points under the mapping MM_TEXT comes back from GetPath with the points the caller gave, also when
 * another mapping was used on the DC and a conversion of points (DPtoLP, LPtoDP) had left its transform behind. The transform from
 * the logical space to the device is recalculated on demand, after the mapping or the world transform was changed.
 */

#include "precomp.h"

static const POINT g_Pts[] = { { 20, 20 }, { 60, 50 }, { 30, 70 }, { 90, 15 } };

typedef enum { K_POLYLINE, K_POLYPOLYLINE, K_POLYLINETO, K_POLYBEZIER, K_POLYGON, K_POLYBEZIERTO } KIND;

static const char *g_KindNames[] = { "Polyline", "PolyPolyline", "PolylineTo", "PolyBezier", "Polygon", "PolyBezierTo" };

static void Check(HDC hdc, KIND kind, const char *what)
{
    POINT pt[16];
    BYTE ty[16];
    DWORD counts[2] = { 2, 2 };
    int n, i, exp = 0;
    BOOL ret = FALSE;
    const POINT *want = g_Pts;
    POINT wantv[8];

    ok(BeginPath(hdc), "%s %s: BeginPath failed\n", g_KindNames[kind], what);
    switch (kind)
    {
        case K_POLYLINE:     ret = Polyline(hdc, g_Pts, 4); exp = 4; break;
        case K_POLYPOLYLINE: ret = PolyPolyline(hdc, g_Pts, counts, 2); exp = 4; break;
        case K_POLYLINETO:   MoveToEx(hdc, 5, 5, NULL); ret = PolylineTo(hdc, g_Pts, 4); exp = 5; break;
        case K_POLYBEZIER:   ret = PolyBezier(hdc, g_Pts, 4); exp = 4; break;
        case K_POLYGON:      ret = Polygon(hdc, g_Pts, 4); exp = 4; break;
        case K_POLYBEZIERTO: MoveToEx(hdc, 5, 5, NULL); ret = PolyBezierTo(hdc, g_Pts, 3); exp = 4; break;
    }
    ok(ret, "%s %s: the call failed\n", g_KindNames[kind], what);
    ok(EndPath(hdc), "%s %s: EndPath failed\n", g_KindNames[kind], what);
    n = GetPath(hdc, pt, ty, ARRAYSIZE(pt));
    ok(n == exp, "%s %s: GetPath gave %d entries, expected %d\n", g_KindNames[kind], what, n, exp);
    if (n == exp)
    {
        if (kind == K_POLYLINETO || kind == K_POLYBEZIERTO)
        {
            wantv[0].x = 5; wantv[0].y = 5;
            for (i = 1; i < exp; i++) wantv[i] = g_Pts[i - 1];
            want = wantv;
        }
        for (i = 0; i < n; i++)
            ok(pt[i].x == want[i].x && pt[i].y == want[i].y, "%s %s: entry %d is (%ld,%ld), expected (%ld,%ld)\n",
               g_KindNames[kind], what, i, pt[i].x, pt[i].y, want[i].x, want[i].y);
        if (kind == K_POLYLINE || kind == K_POLYPOLYLINE)
        {
            ok(ty[0] == PT_MOVETO && ty[1] == PT_LINETO, "%s %s: types %x %x\n", g_KindNames[kind], what, ty[0], ty[1]);
            if (kind == K_POLYPOLYLINE)
                ok(ty[2] == PT_MOVETO && ty[3] == PT_LINETO, "%s %s: types %x %x\n", g_KindNames[kind], what, ty[2], ty[3]);
        }
    }
    AbortPath(hdc);
}

START_TEST(GetPathPolyline)
{
    HDC hdc = CreateCompatibleDC(NULL);
    POINT pt = { 100, 100 };
    XFORM xf = { 2.0f, 0.0f, 0.0f, 2.0f, 5.0f, 7.0f };
    KIND k;

    if (!hdc)
    {
        skip("no DC\n");
        return;
    }

    for (k = K_POLYLINE; k <= K_POLYBEZIERTO; k++)
    {
        /* the mapping and the conversion of an earlier call, then MM_TEXT */
        SetGraphicsMode(hdc, GM_COMPATIBLE);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, 3, 3, NULL);
        DPtoLP(hdc, &pt, 1);
        LPtoDP(hdc, &pt, 1);
        SetMapMode(hdc, MM_TEXT);
        Check(hdc, k, "MM_TEXT after MM_ANISOTROPIC");

        /* and the other way round */
        LPtoDP(hdc, &pt, 1);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, 3, 3, NULL);
        Check(hdc, k, "MM_ANISOTROPIC after MM_TEXT");

        /* the origin of the viewport */
        LPtoDP(hdc, &pt, 1);
        SetViewportOrgEx(hdc, 11, 13, NULL);
        Check(hdc, k, "viewport origin changed");

        /* the world transform */
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetGraphicsMode(hdc, GM_ADVANCED);
        ok(SetWorldTransform(hdc, &xf), "SetWorldTransform failed\n");
        LPtoDP(hdc, &pt, 1);
        ok(ModifyWorldTransform(hdc, NULL, MWT_IDENTITY), "ModifyWorldTransform failed\n");
        Check(hdc, k, "identity after a world transform");
        LPtoDP(hdc, &pt, 1);
        ok(SetWorldTransform(hdc, &xf), "SetWorldTransform failed\n");
        Check(hdc, k, "world transform after identity");
        ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
    }

    DeleteDC(hdc);
}
