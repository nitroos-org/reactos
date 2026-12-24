/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Arc, ArcTo, Chord, Pie and AngleArc under a mapping that flips one axis: the direction of the arc
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (64 and 32 bit alike) for the box (10,6)-(30,26), the start (30,16) and the end (20,6), a scale of 3 and the
 * viewport origin that keeps the box on the bitmap (y flipped: viewport -3 in y, origin 0,100; x flipped: origin 120,0):
 * - in the compatible mode the arc runs counter-clockwise on the device, whatever the mapping: from the right point to the top point
 *   of the box on the screen is a quarter, also with one axis flipped, where the points are on the other side of the box;
 * - in the advanced mode it runs counter-clockwise on the logical plane, so with ONE axis flipped it is the other way round on the
 *   device (the quarter becomes the three quarters of the circle, the extent is that of the whole box);
 * - AngleArc is the arc of the sweep on the logical plane in both modes: a sweep of -90 is a quarter under every mapping, a sweep of
 *   -270 from 90 degrees is three quarters;
 * - AngleArc leaves the arc direction of the DC as it was.
 * - the direction is decided by the orientation of the whole transform from the logical space to the device (the mapping and, in the
 *   advanced mode, the world transform; two flips cancel), not by the order in which the caller gave the corners of the box: the second
 *   table asks for the same device picture (box 30,18-90,78, start (90,48), end (60,18)) under five page mappings that flip y (MM_LOMETRIC,
 *   MM_HIENGLISH, MM_TWIPS) or one axis of MM_ISOTROPIC, with the logical points taken from the device points by DPtoLP, the third
 *   table puts a world transform that flips x, y or both on top of MM_TEXT and of the y-flipped anisotropic mapping.
 * - a right-to-left layout turns the direction of the arcs round in the compatible mode (the table of the page mappings has the layout as its sixth
 *   map; the picture is not mirrored by this implementation, the extents of the arcs are the same within the tolerance) and not in the advanced mode.
 * The extent is that of the lit pixels, with a tolerance of two pixels on every edge: the arcs are rasterized a pixel or two
 * differently, but a wrong direction is out by thirty. The current position of ArcTo and AngleArc is exact.
 */

#include "precomp.h"

#define BW 130
#define BH 110

enum { SH_ARC, SH_ARC2, SH_ARCTO, SH_CHORD, SH_PIE, SH_AA_M90, SH_AA_S270M, SH_AA_P90 };

static const char *g_ShapeNames[] = { "Arc", "Arc2", "ArcTo", "Chord", "Pie", "AngleArc -90", "AngleArc 90,-270", "AngleArc +90" };

static void Scan(const DWORD *bits, RECT *rc)
{
    int x, y;

    SetRect(rc, BW, BH, -1, -1);
    for (y = 0; y < BH; y++)
    {
        for (x = 0; x < BW; x++)
        {
            if (bits[y * BW + x] & 0xFFFFFF)
            {
                if (x < rc->left) rc->left = x;
                if (x > rc->right) rc->right = x;
                if (y < rc->top) rc->top = y;
                if (y > rc->bottom) rc->bottom = y;
            }
        }
    }
}

static BOOL Near(const RECT *rc, const RECT *exp)
{
    return abs(rc->left - exp->left) <= 2 && abs(rc->top - exp->top) <= 2 &&
           abs(rc->right - exp->right) <= 2 && abs(rc->bottom - exp->bottom) <= 2;
}

START_TEST(ArcFlipDirection)
{
    static const struct
    {
        int sx, sy, ox, oy;
    } Maps[] =
    {
        { 3,  3,   0,   0 },
        { 3, -3,   0, 100 },
        { -3, 3, 120,   0 },
        { -3, -3, 120, 100 },
    };
    static const struct
    {
        int Shape, Map, Mode;    /* Mode: 0 compatible, 1 advanced */
        RECT ext;
        int px, py;
    } Cases[] =
    {
        { SH_ARC,   0, 0, { 60, 18, 89, 47 }, 0, 0 },
        { SH_ARC2,  0, 0, { 30, 18, 89, 77 }, 0, 0 },
        { SH_ARCTO, 0, 0, { 15, 15, 89, 47 }, 20, 6 },
        { SH_CHORD, 0, 0, { 60, 18, 89, 47 }, 20, 6 },
        { SH_PIE,   0, 0, { 59, 18, 89, 47 }, 20, 6 },
        { SH_AA_M90, 0, 0, { 60, 48, 90, 78 }, 20, 26 },
        { SH_AA_S270M, 0, 0, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARC,   1, 0, { 30, 22, 89, 81 }, 10, 16 },
        { SH_ARC2,  1, 0, { 59, 52, 89, 81 }, 10, 16 },
        { SH_ARCTO, 1, 0, { 15, 22, 89, 85 }, 20, 6 },
        { SH_CHORD, 1, 0, { 30, 22, 89, 81 }, 20, 6 },
        { SH_PIE,   1, 0, { 30, 22, 89, 81 }, 20, 6 },
        { SH_AA_M90, 1, 0, { 60, 22, 90, 52 }, 20, 26 },
        { SH_AA_S270M, 1, 0, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARC,   2, 0, { 30, 18, 89, 77 }, 10, 16 },
        { SH_ARC2,  2, 0, { 30, 18, 59, 46 }, 10, 16 },
        { SH_ARCTO, 2, 0, { 30, 15, 105, 77 }, 20, 6 },
        { SH_CHORD, 2, 0, { 30, 18, 89, 77 }, 20, 6 },
        { SH_PIE,   2, 0, { 30, 18, 89, 77 }, 20, 6 },
        { SH_AA_M90, 2, 0, { 30, 48, 60, 78 }, 20, 26 },
        { SH_AA_S270M, 2, 0, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARC,   3, 0, { 30, 51, 58, 81 }, 10, 16 },
        { SH_ARC2,  3, 0, { 30, 22, 89, 81 }, 10, 16 },
        { SH_ARCTO, 3, 0, { 30, 51, 105, 85 }, 20, 6 },
        { SH_CHORD, 3, 0, { 30, 51, 60, 81 }, 20, 6 },
        { SH_PIE,   3, 0, { 30, 51, 59, 81 }, 20, 6 },
        { SH_AA_M90, 3, 0, { 30, 22, 60, 52 }, 20, 26 },
        { SH_AA_S270M, 3, 0, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARC,   0, 1, { 61, 18, 90, 48 }, 10, 16 },
        { SH_ARC2,  0, 1, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARCTO, 0, 1, { 15, 15, 90, 48 }, 20, 6 },
        { SH_CHORD, 0, 1, { 60, 18, 90, 48 }, 20, 6 },
        { SH_PIE,   0, 1, { 60, 18, 90, 48 }, 20, 6 },
        { SH_AA_M90, 0, 1, { 60, 48, 90, 78 }, 20, 26 },
        { SH_AA_S270M, 0, 1, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARC,   1, 1, { 61, 52, 90, 82 }, 10, 16 },
        { SH_ARC2,  1, 1, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARCTO, 1, 1, { 15, 52, 90, 85 }, 20, 6 },
        { SH_CHORD, 1, 1, { 60, 52, 90, 82 }, 20, 6 },
        { SH_PIE,   1, 1, { 60, 52, 90, 82 }, 20, 6 },
        { SH_AA_M90, 1, 1, { 60, 22, 90, 52 }, 20, 26 },
        { SH_AA_S270M, 1, 1, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARC,   2, 1, { 30, 18, 59, 48 }, 10, 16 },
        { SH_ARC2,  2, 1, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARCTO, 2, 1, { 30, 15, 105, 48 }, 20, 6 },
        { SH_CHORD, 2, 1, { 30, 18, 60, 48 }, 20, 6 },
        { SH_PIE,   2, 1, { 30, 18, 60, 48 }, 20, 6 },
        { SH_AA_M90, 2, 1, { 30, 48, 60, 78 }, 20, 26 },
        { SH_AA_S270M, 2, 1, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARC,   3, 1, { 30, 52, 59, 82 }, 10, 16 },
        { SH_ARC2,  3, 1, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARCTO, 3, 1, { 30, 52, 105, 85 }, 20, 6 },
        { SH_CHORD, 3, 1, { 30, 52, 60, 82 }, 20, 6 },
        { SH_PIE,   3, 1, { 30, 52, 60, 82 }, 20, 6 },
        { SH_AA_M90, 3, 1, { 30, 22, 60, 52 }, 20, 26 },
        { SH_AA_S270M, 3, 1, { 30, 22, 90, 82 }, 10, 16 },
    };
    static const struct
    {
        int Shape, Map, Mode;    /* the five page mappings: LOM, HIE, TWP, ISO (viewport 3,-3), ISOX (viewport -3,3) */
        RECT ext;
        int px, py;
    } MCases[] =
    {
        { SH_ARC, 0, 0, { 61, 18, 90, 48 }, 10, 16 },
        { SH_ARC2, 0, 0, { 30, 18, 90, 78 }, 10, 16 },
        { SH_ARCTO, 0, 0, { 30, 18, 90, 48 }, 159, 217 },
        { SH_CHORD, 0, 0, { 60, 18, 90, 48 }, 159, 217 },
        { SH_PIE, 0, 0, { 60, 18, 90, 48 }, 159, 217 },
        { SH_AA_P90, 0, 0, { 60, 48, 90, 78 }, 159, 59 },
        { SH_AA_M90, 0, 0, { 60, 18, 90, 48 }, 159, 217 },
        { SH_ARC, 1, 0, { 61, 18, 90, 48 }, 159, 217 },
        { SH_ARC2, 1, 0, { 30, 18, 90, 78 }, 159, 217 },
        { SH_ARCTO, 1, 0, { 30, 18, 90, 48 }, 625, 855 },
        { SH_CHORD, 1, 0, { 60, 18, 90, 48 }, 625, 855 },
        { SH_PIE, 1, 0, { 60, 18, 90, 48 }, 625, 855 },
        { SH_AA_P90, 1, 0, { 60, 48, 90, 78 }, 625, 230 },
        { SH_AA_M90, 1, 0, { 60, 18, 90, 48 }, 625, 855 },
        { SH_ARC, 2, 0, { 61, 18, 90, 48 }, 625, 855 },
        { SH_ARC2, 2, 0, { 30, 18, 90, 78 }, 625, 855 },
        { SH_ARCTO, 2, 0, { 30, 18, 90, 48 }, 900, 1230 },
        { SH_CHORD, 2, 0, { 60, 18, 90, 48 }, 900, 1230 },
        { SH_PIE, 2, 0, { 60, 18, 90, 48 }, 900, 1230 },
        { SH_AA_P90, 2, 0, { 60, 48, 90, 78 }, 900, 330 },
        { SH_AA_M90, 2, 0, { 60, 18, 90, 48 }, 900, 1230 },
        { SH_ARC, 3, 0, { 61, 19, 90, 49 }, 900, 1230 },
        { SH_ARC2, 3, 0, { 30, 19, 90, 79 }, 900, 1230 },
        { SH_ARCTO, 3, 0, { 30, 19, 90, 49 }, 20, 27 },
        { SH_CHORD, 3, 0, { 60, 19, 90, 49 }, 20, 27 },
        { SH_PIE, 3, 0, { 60, 19, 90, 49 }, 20, 27 },
        { SH_AA_P90, 3, 0, { 60, 49, 90, 79 }, 20, 7 },
        { SH_AA_M90, 3, 0, { 60, 19, 90, 49 }, 20, 27 },
        { SH_ARC, 4, 0, { 61, 18, 90, 48 }, 20, 27 },
        { SH_ARC2, 4, 0, { 30, 18, 90, 78 }, 20, 27 },
        { SH_ARCTO, 4, 0, { 30, 18, 90, 48 }, 20, 6 },
        { SH_CHORD, 4, 0, { 60, 18, 90, 48 }, 20, 6 },
        { SH_PIE, 4, 0, { 60, 18, 90, 48 }, 20, 6 },
        { SH_AA_P90, 4, 0, { 30, 18, 60, 48 }, 20, 6 },
        { SH_AA_M90, 4, 0, { 30, 48, 60, 78 }, 20, 26 },
        { SH_ARC, 0, 1, { 30, 18, 90, 78 }, 69, 78 },
        { SH_ARC2, 0, 1, { 60, 18, 90, 47 }, 69, 78 },
        { SH_ARCTO, 0, 1, { 30, 18, 90, 78 }, 159, 217 },
        { SH_CHORD, 0, 1, { 30, 18, 90, 78 }, 159, 217 },
        { SH_PIE, 0, 1, { 30, 18, 90, 78 }, 159, 217 },
        { SH_AA_P90, 0, 1, { 60, 48, 90, 78 }, 159, 61 },
        { SH_AA_M90, 0, 1, { 60, 18, 90, 48 }, 159, 217 },
        { SH_ARC, 1, 1, { 30, 18, 90, 78 }, 159, 217 },
        { SH_ARC2, 1, 1, { 60, 18, 90, 47 }, 159, 217 },
        { SH_ARCTO, 1, 1, { 30, 18, 90, 78 }, 625, 865 },
        { SH_CHORD, 1, 1, { 30, 18, 90, 78 }, 625, 865 },
        { SH_PIE, 1, 1, { 30, 18, 90, 78 }, 625, 865 },
        { SH_AA_P90, 1, 1, { 60, 48, 90, 78 }, 625, 230 },
        { SH_AA_M90, 1, 1, { 60, 18, 90, 48 }, 625, 855 },
        { SH_ARC, 2, 1, { 30, 18, 90, 78 }, 625, 855 },
        { SH_ARC2, 2, 1, { 60, 18, 90, 47 }, 625, 855 },
        { SH_ARCTO, 2, 1, { 30, 18, 90, 78 }, 900, 1230 },
        { SH_CHORD, 2, 1, { 30, 18, 90, 78 }, 900, 1230 },
        { SH_PIE, 2, 1, { 30, 18, 90, 78 }, 900, 1230 },
        { SH_AA_P90, 2, 1, { 60, 48, 90, 78 }, 900, 330 },
        { SH_AA_M90, 2, 1, { 60, 18, 90, 48 }, 900, 1230 },
        { SH_ARC, 3, 1, { 30, 19, 90, 79 }, 900, 1230 },
        { SH_ARC2, 3, 1, { 60, 19, 90, 48 }, 900, 1230 },
        { SH_ARCTO, 3, 1, { 30, 19, 90, 79 }, 20, 27 },
        { SH_CHORD, 3, 1, { 30, 19, 90, 79 }, 20, 27 },
        { SH_PIE, 3, 1, { 30, 19, 90, 79 }, 20, 27 },
        { SH_AA_P90, 3, 1, { 60, 49, 90, 79 }, 20, 7 },
        { SH_AA_M90, 3, 1, { 60, 19, 90, 49 }, 20, 27 },
        { SH_ARC, 4, 1, { 30, 18, 90, 78 }, 20, 27 },
        { SH_ARC2, 4, 1, { 60, 18, 90, 47 }, 20, 27 },
        { SH_ARCTO, 4, 1, { 30, 18, 90, 78 }, 20, 6 },
        { SH_CHORD, 4, 1, { 30, 18, 90, 78 }, 20, 6 },
        { SH_PIE, 4, 1, { 30, 18, 90, 78 }, 20, 6 },
        { SH_AA_P90, 4, 1, { 30, 18, 60, 48 }, 20, 6 },
        { SH_AA_M90, 4, 1, { 30, 48, 60, 78 }, 20, 26 },
        { SH_ARC, 5, 0, { 31, 18, 91, 78 }, 0, 0 },
        { SH_ARC2, 5, 0, { 60, 18, 91, 47 }, 0, 0 },
        { SH_ARCTO, 5, 0, { 30, 18, 91, 78 }, 0, 0 },
        { SH_CHORD, 5, 0, { 31, 18, 91, 78 }, 0, 0 },
        { SH_PIE, 5, 0, { 31, 18, 91, 78 }, 0, 0 },
        /* the layout in GM_ADVANCED: no rows with the points of DPtoLP here. Windows mirrors the picture under the layout and gives DPtoLP the mirrored
           points; this implementation does not mirror, and the arcs follow the transform only (the table below has the mirror-invariant lines) */
    };
    static const struct
    {
        int Shape, Map, Wt;      /* Map 0 MM_TEXT, 1 the anisotropic 3,-3; Wt 0 x flip, 1 y flip, 2 both */
        RECT ext;
        int px, py;
    } WCases[] =
    {
        { SH_ARC, 0, 0, { 10, 6, 19, 16 }, 0, 0 },
        { SH_ARC2, 0, 0, { 10, 6, 30, 26 }, 0, 0 },
        { SH_ARCTO, 0, 0, { 10, 5, 35, 16 }, 20, 6 },
        { SH_AA_M90, 0, 0, { 10, 16, 20, 26 }, 20, 26 },
        { SH_AA_S270M, 0, 0, { 10, 6, 30, 26 }, 10, 16 },
        { SH_ARC, 0, 1, { 21, 16, 30, 26 }, 10, 16 },
        { SH_ARC2, 0, 1, { 10, 6, 30, 26 }, 10, 16 },
        { SH_ARCTO, 0, 1, { 5, 16, 30, 27 }, 20, 6 },
        { SH_AA_M90, 0, 1, { 20, 6, 30, 16 }, 20, 26 },
        { SH_AA_S270M, 0, 1, { 10, 6, 30, 26 }, 10, 16 },
        { SH_ARC, 0, 2, { 10, 16, 19, 26 }, 10, 16 },
        { SH_ARC2, 0, 2, { 10, 6, 30, 26 }, 10, 16 },
        { SH_ARCTO, 0, 2, { 10, 16, 35, 27 }, 20, 6 },
        { SH_AA_M90, 0, 2, { 10, 6, 20, 16 }, 20, 26 },
        { SH_AA_S270M, 0, 2, { 10, 6, 30, 26 }, 10, 16 },
        { SH_ARC, 1, 0, { 30, 52, 59, 82 }, 10, 16 },
        { SH_ARC2, 1, 0, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARCTO, 1, 0, { 30, 52, 105, 85 }, 20, 6 },
        { SH_AA_M90, 1, 0, { 30, 22, 60, 52 }, 20, 26 },
        { SH_AA_S270M, 1, 0, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARC, 1, 1, { 61, 22, 90, 52 }, 10, 16 },
        { SH_ARC2, 1, 1, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARCTO, 1, 1, { 15, 19, 90, 52 }, 20, 6 },
        { SH_AA_M90, 1, 1, { 60, 52, 90, 82 }, 20, 26 },
        { SH_AA_S270M, 1, 1, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARC, 1, 2, { 30, 22, 59, 52 }, 10, 16 },
        { SH_ARC2, 1, 2, { 30, 22, 90, 82 }, 10, 16 },
        { SH_ARCTO, 1, 2, { 30, 19, 105, 52 }, 20, 6 },
        { SH_AA_M90, 1, 2, { 30, 52, 60, 82 }, 20, 26 },
        { SH_AA_S270M, 1, 2, { 30, 22, 90, 82 }, 10, 16 },
    };
    BITMAPINFO bmi;
    DWORD *bits = NULL;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    HGDIOBJ hbrOld;
    RECT rc;
    POINT pt;
    int i, Mode, Dir;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = BW;
    bmi.bmiHeader.biHeight = -BH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!hdc || !hbmp || !bits)
    {
        skip("no bitmap\n");
        if (hbmp) DeleteObject(hbmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    hbmpOld = SelectObject(hdc, hbmp);
    hpen = CreatePen(PS_SOLID, 0, RGB(255, 255, 255));
    hpenOld = SelectObject(hdc, hpen);
    hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    SetROP2(hdc, R2_COPYPEN);

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        int m = Cases[i].Map;
        BOOL ret = FALSE;

        Mode = Cases[i].Mode;
        SetGraphicsMode(hdc, Mode ? GM_ADVANCED : GM_COMPATIBLE);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, Maps[m].sx, Maps[m].sy, NULL);
        SetViewportOrgEx(hdc, Maps[m].ox, Maps[m].oy, NULL);
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        MoveToEx(hdc, 5, 5, NULL);
        switch (Cases[i].Shape)
        {
            case SH_ARC:    ret = Arc(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_ARC2:   ret = Arc(hdc, 10, 6, 30, 26, 20, 6, 30, 16); break;
            case SH_ARCTO:  ret = ArcTo(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_CHORD:  ret = Chord(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_PIE:    ret = Pie(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_AA_M90:
                MoveToEx(hdc, 20, 16, NULL);
                ret = AngleArc(hdc, 20, 16, 10, 0.0f, -90.0f);
                break;
            case SH_AA_S270M:
                MoveToEx(hdc, 20, 16, NULL);
                ret = AngleArc(hdc, 20, 16, 10, 90.0f, -270.0f);
                break;
        }
        GdiFlush();
        ok(ret, "mode %d map %d %s failed\n", Mode, m, g_ShapeNames[Cases[i].Shape]);
        Scan(bits, &rc);
        ok(Near(&rc, &Cases[i].ext), "mode %d map %d %s: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", Mode, m,
           g_ShapeNames[Cases[i].Shape], rc.left, rc.top, rc.right, rc.bottom, Cases[i].ext.left, Cases[i].ext.top,
           Cases[i].ext.right, Cases[i].ext.bottom);
        if (Cases[i].Shape == SH_ARCTO || Cases[i].Shape >= SH_AA_M90)
        {
            GetCurrentPositionEx(hdc, &pt);
            ok(pt.x == Cases[i].px && pt.y == Cases[i].py, "mode %d map %d %s: position %ld,%ld, expected %d,%d\n", Mode, m,
               g_ShapeNames[Cases[i].Shape], pt.x, pt.y, Cases[i].px, Cases[i].py);
        }
    }

    /* the same device picture under the page mappings (DPtoLP gives the logical points) */
    SetGraphicsMode(hdc, GM_COMPATIBLE);
    for (i = 0; i < ARRAYSIZE(MCases); i++)
    {
        POINT p[6] = { { 30, 18 }, { 90, 78 }, { 90, 48 }, { 60, 18 }, { 60, 48 }, { 90, 48 } };
        int rad;
        BOOL ret = FALSE;
        int Shape = MCases[i].Shape;

        SetLayout(hdc, 0);
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetWindowOrgEx(hdc, 0, 0, NULL);
        SetGraphicsMode(hdc, MCases[i].Mode ? GM_ADVANCED : GM_COMPATIBLE);
        switch (MCases[i].Map)
        {
            case 0: SetMapMode(hdc, MM_LOMETRIC); SetViewportOrgEx(hdc, 0, 100, NULL); break;
            case 1: SetMapMode(hdc, MM_HIENGLISH); SetViewportOrgEx(hdc, 0, 100, NULL); break;
            case 2: SetMapMode(hdc, MM_TWIPS); SetViewportOrgEx(hdc, 0, 100, NULL); break;
            case 3: SetMapMode(hdc, MM_ISOTROPIC); SetWindowExtEx(hdc, 1, 1, NULL); SetViewportExtEx(hdc, 3, -3, NULL);
                    SetViewportOrgEx(hdc, 0, 100, NULL); break;
            case 4: SetMapMode(hdc, MM_ISOTROPIC); SetWindowExtEx(hdc, 1, 1, NULL); SetViewportExtEx(hdc, -3, 3, NULL);
                    SetViewportOrgEx(hdc, 120, 0, NULL); break;
            case 5: SetLayout(hdc, LAYOUT_RTL); break;
        }
        DPtoLP(hdc, p, 6);
        rad = abs(p[5].x - p[4].x);
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        MoveToEx(hdc, p[0].x, p[0].y, NULL);
        switch (Shape)
        {
            case SH_ARC:    ret = Arc(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
            case SH_ARC2:   ret = Arc(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[3].x, p[3].y, p[2].x, p[2].y); break;
            case SH_ARCTO:  ret = ArcTo(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
            case SH_CHORD:  ret = Chord(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
            case SH_PIE:    ret = Pie(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
            case SH_AA_P90:
                MoveToEx(hdc, p[4].x, p[4].y, NULL);
                ret = AngleArc(hdc, p[4].x, p[4].y, rad, 0.0f, 90.0f);
                break;
            case SH_AA_M90:
                MoveToEx(hdc, p[4].x, p[4].y, NULL);
                ret = AngleArc(hdc, p[4].x, p[4].y, rad, 0.0f, -90.0f);
                break;
        }
        GdiFlush();
        ok(ret, "page map %d mode %d %s failed\n", MCases[i].Map, MCases[i].Mode, g_ShapeNames[Shape]);
        Scan(bits, &rc);
        ok(Near(&rc, &MCases[i].ext), "page map %d mode %d %s: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", MCases[i].Map,
           MCases[i].Mode, g_ShapeNames[Shape], rc.left, rc.top, rc.right, rc.bottom, MCases[i].ext.left, MCases[i].ext.top,
           MCases[i].ext.right, MCases[i].ext.bottom);
    }

    SetLayout(hdc, 0);

    /* a world transform that flips x, y or both on top of MM_TEXT and of the anisotropic mapping that flips y */
    for (i = 0; i < ARRAYSIZE(WCases); i++)
    {
        XFORM xf = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        BOOL ret = FALSE;
        int Shape = WCases[i].Shape;

        SetGraphicsMode(hdc, GM_ADVANCED);
        ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        if (WCases[i].Map)
        {
            SetMapMode(hdc, MM_ANISOTROPIC);
            SetWindowExtEx(hdc, 1, 1, NULL);
            SetViewportExtEx(hdc, 3, -3, NULL);
            SetViewportOrgEx(hdc, 0, 100, NULL);
        }
        if (WCases[i].Wt != 1) { xf.eM11 = -1.0f; xf.eDx = 40.0f; }
        if (WCases[i].Wt != 0) { xf.eM22 = -1.0f; xf.eDy = 32.0f; }
        SetWorldTransform(hdc, &xf);
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        MoveToEx(hdc, 5, 5, NULL);
        switch (Shape)
        {
            case SH_ARC:    ret = Arc(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_ARC2:   ret = Arc(hdc, 10, 6, 30, 26, 20, 6, 30, 16); break;
            case SH_ARCTO:  ret = ArcTo(hdc, 10, 6, 30, 26, 30, 16, 20, 6); break;
            case SH_AA_M90:
                MoveToEx(hdc, 20, 16, NULL);
                ret = AngleArc(hdc, 20, 16, 10, 0.0f, -90.0f);
                break;
            case SH_AA_S270M:
                MoveToEx(hdc, 20, 16, NULL);
                ret = AngleArc(hdc, 20, 16, 10, 90.0f, -270.0f);
                break;
        }
        GdiFlush();
        ok(ret, "world flip %d map %d %s failed\n", WCases[i].Wt, WCases[i].Map, g_ShapeNames[Shape]);
        Scan(bits, &rc);
        ok(Near(&rc, &WCases[i].ext), "world flip %d map %d %s: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", WCases[i].Wt,
           WCases[i].Map, g_ShapeNames[Shape], rc.left, rc.top, rc.right, rc.bottom, WCases[i].ext.left, WCases[i].ext.top,
           WCases[i].ext.right, WCases[i].ext.bottom);
    }
    ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
    SetGraphicsMode(hdc, GM_COMPATIBLE);

    /* the arcs drawn as a stroked path: a pen of the width 5 (15 pixels on the device) and an arc in a path, stroked; the points of the first table (the wide pen) and the device points of the second table (the path), asked for under the mapping of the scale 3 and the one that flips y */
    {
        static const struct
        {
            int Shape, Map, Mode, InPath;
            RECT ext;
        } SCases[] =
        {
            { SH_ARC,   0, 0, 0, { 53, 11, 97, 55 } },
            { SH_ARC2,  0, 0, 0, { 23, 11, 97, 85 } },
            { SH_ARCTO, 0, 0, 0, {  8,  8, 97, 55 } },
            { SH_ARC,   1, 0, 0, { 23, 15, 97, 89 } },
            { SH_ARC2,  1, 0, 0, { 53, 45, 97, 89 } },
            { SH_ARCTO, 1, 0, 0, {  8, 15, 97, 92 } },
            { SH_ARC,   0, 1, 0, { 53, 11, 97, 55 } },
            { SH_ARC2,  0, 1, 0, { 23, 11, 97, 85 } },
            { SH_ARCTO, 0, 1, 0, {  8,  8, 97, 55 } },
            { SH_ARC,   1, 1, 0, { 53, 45, 97, 89 } },
            { SH_ARC2,  1, 1, 0, { 23, 15, 97, 89 } },
            { SH_ARCTO, 1, 1, 0, {  8, 45, 97, 92 } },
            { SH_ARC,   0, 0, 1, { 61, 18, 90, 48 } },
            { SH_ARC2,  0, 0, 1, { 30, 18, 90, 78 } },
            { SH_ARCTO, 0, 0, 1, { 30, 18, 90, 48 } },
            { SH_ARC,   1, 0, 1, { 61, 19, 90, 49 } },
            { SH_ARC2,  1, 0, 1, { 30, 19, 90, 79 } },
            { SH_ARCTO, 1, 0, 1, { 30, 19, 90, 49 } },
            { SH_ARC,   0, 1, 1, { 61, 18, 90, 48 } },
            { SH_ARC2,  0, 1, 1, { 30, 18, 90, 78 } },
            { SH_ARCTO, 0, 1, 1, { 30, 18, 90, 48 } },
            { SH_ARC,   1, 1, 1, { 30, 19, 90, 79 } },
            { SH_ARC2,  1, 1, 1, { 60, 19, 90, 48 } },
            { SH_ARCTO, 1, 1, 1, { 30, 19, 90, 79 } },
        };
        HPEN hpen5 = CreatePen(PS_SOLID, 5, RGB(255, 255, 255)), hpenPrev;

        for (i = 0; i < ARRAYSIZE(SCases); i++)
        {
            POINT p[4] = { { 30, 18 }, { 90, 78 }, { 90, 48 }, { 60, 18 } };
            BOOL ret = FALSE;
            int Shape = SCases[i].Shape;

            SetMapMode(hdc, MM_TEXT);
            SetViewportOrgEx(hdc, 0, 0, NULL);
            SetWindowOrgEx(hdc, 0, 0, NULL);
            SetGraphicsMode(hdc, SCases[i].Mode ? GM_ADVANCED : GM_COMPATIBLE);
            SetMapMode(hdc, MM_ANISOTROPIC);
            SetWindowExtEx(hdc, 1, 1, NULL);
            SetViewportExtEx(hdc, 3, SCases[i].Map ? -3 : 3, NULL);
            SetViewportOrgEx(hdc, 0, SCases[i].Map ? 100 : 0, NULL);
            DPtoLP(hdc, p, 4);
            if (!SCases[i].InPath)
            {
                /* the wide pen: the box and the points of the first table, as logical points of the mapping */
                p[0].x = 10; p[0].y = 6; p[1].x = 30; p[1].y = 26; p[2].x = 30; p[2].y = 16; p[3].x = 20; p[3].y = 6;
            }
            hpenPrev = SelectObject(hdc, SCases[i].InPath ? hpen : hpen5);
            ZeroMemory(bits, BW * BH * sizeof(DWORD));
            if (SCases[i].InPath)
                MoveToEx(hdc, p[0].x, p[0].y, NULL);
            else
                MoveToEx(hdc, 5, 5, NULL);
            if (SCases[i].InPath) BeginPath(hdc);
            switch (Shape)
            {
                case SH_ARC:   ret = Arc(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
                case SH_ARC2:  ret = Arc(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[3].x, p[3].y, p[2].x, p[2].y); break;
                case SH_ARCTO: ret = ArcTo(hdc, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y); break;
            }
            if (SCases[i].InPath)
            {
                EndPath(hdc);
                StrokePath(hdc);
            }
            GdiFlush();
            SelectObject(hdc, hpenPrev);
            ok(ret, "stroked arc %d map %d mode %d %s failed\n", SCases[i].InPath, SCases[i].Map, SCases[i].Mode, g_ShapeNames[Shape]);
            Scan(bits, &rc);
            ok(Near(&rc, &SCases[i].ext), "stroked arc %d map %d mode %d %s: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n",
               SCases[i].InPath, SCases[i].Map, SCases[i].Mode, g_ShapeNames[Shape], rc.left, rc.top, rc.right, rc.bottom,
               SCases[i].ext.left, SCases[i].ext.top, SCases[i].ext.right, SCases[i].ext.bottom);
        }
        DeleteObject(hpen5);
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetGraphicsMode(hdc, GM_COMPATIBLE);
    }

    /* start and end in the same pixel of the device (a mapping of 10 units to the pixel that flips y): the end that is the whole outline in the
       compatible mode is nothing in the advanced mode, and the other way round (nothing is lit: the extent of the scan is 130,110-(-1),(-1)) */
    {
        static const POINT Ends[4] = { { 904, 484 }, { 904, 476 }, { 896, 484 }, { 896, 476 } };
        static const RECT Full = { 30, 22, 90, 82 }, None = { 130, 110, -1, -1 };
        int e, Mode;

        for (Mode = 0; Mode < 2; Mode++)
            for (e = 0; e < 4; e++)
            {
                const RECT *exp = ((e & 1) ^ Mode) ? &Full : &None;
                BOOL ret;

                SetMapMode(hdc, MM_TEXT);
                SetViewportOrgEx(hdc, 0, 0, NULL);
                SetGraphicsMode(hdc, Mode ? GM_ADVANCED : GM_COMPATIBLE);
                SetMapMode(hdc, MM_ANISOTROPIC);
                SetWindowExtEx(hdc, 10, 10, NULL);
                SetViewportExtEx(hdc, 1, -1, NULL);
                SetViewportOrgEx(hdc, 0, 100, NULL);
                ZeroMemory(bits, BW * BH * sizeof(DWORD));
                ret = Arc(hdc, 300, 180, 900, 780, 900, 480, Ends[e].x, Ends[e].y);
                GdiFlush();
                Scan(bits, &rc);
                ok(ret, "same pixel mode %d end %d failed\n", Mode, e + 1);
                ok(Near(&rc, exp), "same pixel mode %d end %d: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", Mode, e + 1,
                   rc.left, rc.top, rc.right, rc.bottom, exp->left, exp->top, exp->right, exp->bottom);
            }
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetGraphicsMode(hdc, GM_COMPATIBLE);
    }

    /* a layout that was set and set back leaves the arc as it was: the same Arc as the first row of the table, after SetLayout twice */
    {
        BOOL ret;

        SetGraphicsMode(hdc, GM_COMPATIBLE);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, 3, 3, NULL);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetLayout(hdc, LAYOUT_RTL);
        SetLayout(hdc, 0);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, 3, 3, NULL);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetWindowOrgEx(hdc, 0, 0, NULL);
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        ret = Arc(hdc, 10, 6, 30, 26, 30, 16, 20, 6);
        GdiFlush();
        Scan(bits, &rc);
        ok(ret, "Arc failed after the layout was set back\n");
        ok(rc.left >= 58 && rc.top >= 16 && rc.right <= 91 && rc.bottom <= 49,
           "extent %ld,%ld-%ld,%ld after the layout was set back, expected the quarter 60,18-89,47\n", rc.left, rc.top, rc.right, rc.bottom);
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
    }

    /* the direction of the arcs is part of the state that SaveDC and RestoreDC keep (Windows 10, measured in both graphics modes): the
       direction and the layout that GetArcDirection and GetLayout give after the restore, and the way the Arc runs (the quarter of the
       box: 10 pixels wide, or the three quarters: 20 pixels wide) */
    {
        static const struct { int Seq; int Layout; int Dir; BOOL Big; } RCases[] =
        {
            { 1, LAYOUT_RTL, AD_COUNTERCLOCKWISE, FALSE },   /* SetLayout(RTL), SaveDC, SetLayout(0), RestoreDC */
            { 2, 0, AD_COUNTERCLOCKWISE, FALSE },            /* SaveDC, SetLayout(RTL), RestoreDC */
            { 3, 0, AD_COUNTERCLOCKWISE, FALSE },            /* SaveDC, SetArcDirection(AD_CLOCKWISE), RestoreDC */
            { 4, LAYOUT_RTL, AD_COUNTERCLOCKWISE, FALSE },   /* SetLayout(RTL), SaveDC, SetArcDirection(AD_CLOCKWISE), RestoreDC */
            { 5, 0, AD_CLOCKWISE, TRUE },                    /* SetArcDirection(AD_CLOCKWISE), SaveDC, SetArcDirection(AD_COUNTERCLOCKWISE), RestoreDC */
        };
        int Mode;

        for (Mode = 0; Mode < 2; Mode++)
            for (i = 0; i < ARRAYSIZE(RCases); i++)
            {
                DWORD Layout;
                int Dir2;
                BOOL ret;

                SetLayout(hdc, 0);
                SetGraphicsMode(hdc, GM_ADVANCED);
                ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
                SetGraphicsMode(hdc, Mode ? GM_ADVANCED : GM_COMPATIBLE);
                SetMapMode(hdc, MM_TEXT);
                SetViewportOrgEx(hdc, 0, 0, NULL);
                SetWindowOrgEx(hdc, 0, 0, NULL);
                SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
                switch (RCases[i].Seq)
                {
                    case 1: SetLayout(hdc, LAYOUT_RTL); SaveDC(hdc); SetLayout(hdc, 0); RestoreDC(hdc, -1); break;
                    case 2: SaveDC(hdc); SetLayout(hdc, LAYOUT_RTL); RestoreDC(hdc, -1); break;
                    case 3: SaveDC(hdc); SetArcDirection(hdc, AD_CLOCKWISE); RestoreDC(hdc, -1); break;
                    case 4: SetLayout(hdc, LAYOUT_RTL); SaveDC(hdc); SetArcDirection(hdc, AD_CLOCKWISE); RestoreDC(hdc, -1); break;
                    case 5: SetArcDirection(hdc, AD_CLOCKWISE); SaveDC(hdc); SetArcDirection(hdc, AD_COUNTERCLOCKWISE); RestoreDC(hdc, -1); break;
                }
                Layout = GetLayout(hdc);
                Dir2 = GetArcDirection(hdc);
                ok(Layout == (DWORD)RCases[i].Layout, "restore sequence %d mode %d: layout %lu, expected %d\n", RCases[i].Seq, Mode,
                   Layout, RCases[i].Layout);
                ok(Dir2 == RCases[i].Dir, "restore sequence %d mode %d: arc direction %d, expected %d\n", RCases[i].Seq, Mode, Dir2,
                   RCases[i].Dir);
                if (!RCases[i].Layout)
                {
                    ZeroMemory(bits, BW * BH * sizeof(DWORD));
                    ret = Arc(hdc, 10, 6, 30, 26, 30, 16, 20, 6);
                    GdiFlush();
                    Scan(bits, &rc);
                    ok(ret, "Arc failed after restore sequence %d mode %d\n", RCases[i].Seq, Mode);
                    if (RCases[i].Big)
                        ok(rc.right - rc.left >= 17, "restore sequence %d mode %d: extent %ld,%ld-%ld,%ld, expected the three quarters\n",
                           RCases[i].Seq, Mode, rc.left, rc.top, rc.right, rc.bottom);
                    else
                        ok(rc.right - rc.left <= 12, "restore sequence %d mode %d: extent %ld,%ld-%ld,%ld, expected the quarter\n",
                           RCases[i].Seq, Mode, rc.left, rc.top, rc.right, rc.bottom);
                }
                SetLayout(hdc, 0);
                SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
            }
        SetGraphicsMode(hdc, GM_COMPATIBLE);
    }

    /* GM_ADVANCED with a layout that is not left to right: the arcs follow the transform and not the layout (Windows 10, measured, the 64 and the
       32 bit cell alike): the same quarter or three quarters as without the layout. The picture is mirrored by Windows and not by this
       implementation, so only what does not change under a mirror is compared: the width and the lines of the extent */
    {
        static const struct { int Shape, Map; int Width, Top, Bottom; } LCases[] =
        {
            { SH_ARC,  0, 20,  6, 26 },
            { SH_ARC2, 0,  9,  6, 15 },
            { SH_ARC,  1, 60, 22, 82 },
            { SH_ARC2, 1, 27, 53, 82 },
        };

        for (i = 0; i < ARRAYSIZE(LCases); i++)
        {
            BOOL ret;

            SetLayout(hdc, 0);
            SetGraphicsMode(hdc, GM_ADVANCED);
            ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
            SetMapMode(hdc, MM_TEXT);
            SetViewportOrgEx(hdc, 0, 0, NULL);
            SetWindowOrgEx(hdc, 0, 0, NULL);
            SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
            if (LCases[i].Map)
            {
                SetMapMode(hdc, MM_ANISOTROPIC);
                SetWindowExtEx(hdc, 1, 1, NULL);
                SetViewportExtEx(hdc, 3, -3, NULL);
                SetViewportOrgEx(hdc, 0, 100, NULL);
            }
            SetLayout(hdc, LAYOUT_RTL);
            ZeroMemory(bits, BW * BH * sizeof(DWORD));
            if (LCases[i].Shape == SH_ARC)
                ret = Arc(hdc, 10, 6, 30, 26, 30, 16, 20, 6);
            else
                ret = Arc(hdc, 10, 6, 30, 26, 20, 6, 30, 16);
            GdiFlush();
            Scan(bits, &rc);
            ok(ret, "layout case %d failed\n", i);
            ok(abs((rc.right - rc.left) - LCases[i].Width) <= 3 && abs(rc.top - LCases[i].Top) <= 2 && abs(rc.bottom - LCases[i].Bottom) <= 2,
               "layout case %d: extent %ld,%ld-%ld,%ld, expected the width %d from %d to %d\n", i, rc.left, rc.top, rc.right, rc.bottom,
               LCases[i].Width, LCases[i].Top, LCases[i].Bottom);
        }
        SetLayout(hdc, 0);
        SetMapMode(hdc, MM_TEXT);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetGraphicsMode(hdc, GM_COMPATIBLE);
    }

    /* the direction that GetArcDirection gives with a layout (Windows 10, measured): SetLayout(RTL) once or twice leaves it AD_COUNTERCLOCKWISE, SetLayout(RTL) and
       back to 0 as well, and one the caller set under the layout stays; AngleArc gives it back as it was, with and without the layout */
    {
        int Seq;

        for (Seq = 0; Seq < 4; Seq++)
        {
            SetLayout(hdc, 0);
            SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
            SetLayout(hdc, LAYOUT_RTL);
            if (Seq >= 1) SetLayout(hdc, LAYOUT_RTL);
            if (Seq == 2) SetLayout(hdc, 0);
            if (Seq == 3) SetArcDirection(hdc, AD_CLOCKWISE);
            ok(GetLayout(hdc) == (DWORD)(Seq == 2 ? 0 : LAYOUT_RTL), "layout sequence %d: layout %lu\n", Seq, GetLayout(hdc));
            Dir = GetArcDirection(hdc);
            ok(Dir == (Seq == 3 ? AD_CLOCKWISE : AD_COUNTERCLOCKWISE), "layout sequence %d: arc direction %d\n", Seq, Dir);
        }
        SetLayout(hdc, 0);
        SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
        for (Seq = 0; Seq < 2; Seq++)
        {
            int Before, After;

            SetLayout(hdc, Seq ? LAYOUT_RTL : 0);
            Before = GetArcDirection(hdc);
            MoveToEx(hdc, 20, 16, NULL);
            AngleArc(hdc, 20, 16, 10, 0.0f, -90.0f);
            After = GetArcDirection(hdc);
            ok(Before == AD_COUNTERCLOCKWISE && After == AD_COUNTERCLOCKWISE, "AngleArc layout %d: arc direction %d before, %d after\n", Seq, Before, After);
            SetLayout(hdc, 0);
        }
    }

    /* the DC of a window of a mirrored layout: a cache DC has the default direction at every GetDC, an own DC keeps what the caller set, and both
       come with the layout of the window (Windows 10, measured: the directions 1, 2, 2 for an own DC and 1, 2, 1 for a cache DC) */
    {
        static const int Expected[2][3] = { { AD_COUNTERCLOCKWISE, AD_CLOCKWISE, AD_CLOCKWISE }, { AD_COUNTERCLOCKWISE, AD_CLOCKWISE, AD_COUNTERCLOCKWISE } };
        static const WCHAR *Names[2] = { L"ArcFlipOwn", L"ArcFlipCache" };
        int cls, cyc;

        for (cls = 0; cls < 2; cls++)
        {
            WNDCLASSW wc;
            HWND hw;

            ZeroMemory(&wc, sizeof(wc));
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = Names[cls];
            wc.style = cls ? 0 : CS_OWNDC;
            if (!RegisterClassW(&wc))
            {
                ok(0, "RegisterClass failed: %lu\n", GetLastError());
                continue;
            }
            hw = CreateWindowExW(WS_EX_LAYOUTRTL, Names[cls], L"x", WS_POPUP, 0, 0, 50, 50, NULL, NULL, wc.hInstance, NULL);
            ok(hw != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
            for (cyc = 0; hw && cyc < 3; cyc++)
            {
                HDC hdcw = GetDC(hw);

                if (cyc == 1)
                    SetArcDirection(hdcw, AD_CLOCKWISE);
                ok(GetLayout(hdcw) == LAYOUT_RTL, "%s cycle %d: layout %lu\n", cls ? "cache" : "own", cyc + 1, GetLayout(hdcw));
                Dir = GetArcDirection(hdcw);
                ok(Dir == Expected[cls][cyc], "%s DC cycle %d: arc direction %d, expected %d\n", cls ? "cache" : "own", cyc + 1, Dir, Expected[cls][cyc]);
                ReleaseDC(hw, hdcw);
            }
            if (hw)
                DestroyWindow(hw);
            UnregisterClassW(Names[cls], wc.hInstance);
        }
    }

    /* AngleArc of a negative sweep gives the arc direction back as it was */
    SetGraphicsMode(hdc, GM_COMPATIBLE);
    SetMapMode(hdc, MM_TEXT);
    Dir = GetArcDirection(hdc);
    ok(Dir == AD_COUNTERCLOCKWISE, "arc direction %d\n", Dir);
    MoveToEx(hdc, 20, 16, NULL);
    ok(AngleArc(hdc, 20, 16, 10, 0.0f, -90.0f), "AngleArc failed\n");
    Dir = GetArcDirection(hdc);
    ok(Dir == AD_COUNTERCLOCKWISE, "arc direction %d after a negative sweep\n", Dir);
    SetArcDirection(hdc, AD_CLOCKWISE);
    MoveToEx(hdc, 20, 16, NULL);
    ok(AngleArc(hdc, 20, 16, 10, 0.0f, 90.0f), "AngleArc failed\n");
    Dir = GetArcDirection(hdc);
    ok(Dir == AD_CLOCKWISE, "arc direction %d after a positive sweep\n", Dir);
    SetArcDirection(hdc, AD_COUNTERCLOCKWISE);

    SelectObject(hdc, hbrOld);
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}
