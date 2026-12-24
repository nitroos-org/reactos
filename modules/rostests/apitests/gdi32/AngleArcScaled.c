/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AngleArc() under a mapping that scales and flips: the circle covers the device pixels of x-r to x+r
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The circle of AngleArc covers the device pixels from x-r to x+r and from y-r to y+r, whatever the mapping, in GM_COMPATIBLE and
 * in GM_ADVANCED (measured on Windows 10, 64 and 32 bit alike): the extent of a full circle of the radius 10 around the logical
 * point (30,24) with a scale of 2 is 40,28-80,68 (41 pixels across), around (20,16) with a scale of 3 it is 30,18-90,78 (61 across),
 * with y flipped (viewport -3, origin 0,100) 30,22-90,82, with x flipped (origin 120,0) 30,18-90,78, with both 30,22-90,82. The pen has
 * the width 0: a pen of the width 1 is as wide as the scale on the device.
 *
 * A counter-clockwise sweep of 90 degrees from 0 is a quarter of that circle in every one of the mappings, also with one axis flipped
 * (measured on Windows 10, both graphics modes): the extent of the quarter is 60,28-80,48 for the scale 2, 60,18-90,48 for the scale
 * 3, 60,52-90,82 with y flipped, 30,18-60,48 with x flipped and 30,52-60,82 with both, and the current position afterwards is the end
 * point of the arc in logical coordinates.
 */

#include "precomp.h"

#define BW 130
#define BH 110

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

START_TEST(AngleArcScaled)
{
    static const struct
    {
        int sx, sy, ox, oy;      /* viewport extents and origin; the window extents are 1,1 */
        int cx, cy;              /* the logical centre */
        RECT ext;                /* the measured extent */
        RECT ext90;              /* the measured extent of the sweep of 90 degrees */
        int px, py;              /* the current position after it */
    } Maps[] =
    {
        { 2,  2,   0,   0, 30, 24, { 40, 28, 80, 68 }, { 60, 28, 80, 48 }, 30, 14 },
        { 3,  3,   0,   0, 20, 16, { 30, 18, 90, 78 }, { 60, 18, 90, 48 }, 20, 6 },
        { 3, -3,   0, 100, 20, 16, { 30, 22, 90, 82 }, { 60, 52, 90, 82 }, 20, 6 },
        { -3, 3, 120,   0, 20, 16, { 30, 18, 90, 78 }, { 30, 18, 60, 48 }, 20, 6 },
        { -3, -3, 120, 100, 20, 16, { 30, 22, 90, 82 }, { 30, 52, 60, 82 }, 20, 6 },
    };
    BITMAPINFO bmi;
    DWORD *bits = NULL;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    RECT rc;
    int i, Mode;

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
    hpen = CreatePen(PS_SOLID, 0, RGB(255, 255, 255)); /* width 0: one device pixel under any mapping */
    hpenOld = SelectObject(hdc, hpen);
    SetROP2(hdc, R2_COPYPEN);

    for (Mode = 0; Mode < 2; Mode++)
    {
        for (i = 0; i < ARRAYSIZE(Maps); i++)
        {
            SetGraphicsMode(hdc, Mode ? GM_ADVANCED : GM_COMPATIBLE);
            SetMapMode(hdc, MM_ANISOTROPIC);
            SetWindowExtEx(hdc, 1, 1, NULL);
            SetViewportExtEx(hdc, Maps[i].sx, Maps[i].sy, NULL);
            SetViewportOrgEx(hdc, Maps[i].ox, Maps[i].oy, NULL);
            ZeroMemory(bits, BW * BH * sizeof(DWORD));
            MoveToEx(hdc, Maps[i].cx, Maps[i].cy, NULL);
            ok(AngleArc(hdc, Maps[i].cx, Maps[i].cy, 10, 0.0f, 360.0f), "AngleArc failed\n");
            GdiFlush();
            Scan(bits, &rc);
            ok(EqualRect(&rc, &Maps[i].ext), "mode %d map %d: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", Mode, i,
               rc.left, rc.top, rc.right, rc.bottom, Maps[i].ext.left, Maps[i].ext.top, Maps[i].ext.right, Maps[i].ext.bottom);

            /* the quarter: a counter-clockwise sweep of 90 degrees */
            {
                POINT pt;

                ZeroMemory(bits, BW * BH * sizeof(DWORD));
                MoveToEx(hdc, Maps[i].cx, Maps[i].cy, NULL);
                ok(AngleArc(hdc, Maps[i].cx, Maps[i].cy, 10, 0.0f, 90.0f), "AngleArc of 90 degrees failed\n");
                GdiFlush();
                Scan(bits, &rc);
                ok(EqualRect(&rc, &Maps[i].ext90), "mode %d map %d: sweep 90: extent %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n",
                   Mode, i, rc.left, rc.top, rc.right, rc.bottom, Maps[i].ext90.left, Maps[i].ext90.top, Maps[i].ext90.right,
                   Maps[i].ext90.bottom);
                GetCurrentPositionEx(hdc, &pt);
                ok(pt.x == Maps[i].px && pt.y == Maps[i].py, "mode %d map %d: sweep 90: position %ld,%ld, expected %d,%d\n",
                   Mode, i, pt.x, pt.y, Maps[i].px, Maps[i].py);
            }
        }
    }

    SetMapMode(hdc, MM_TEXT);
    SetGraphicsMode(hdc, GM_COMPATIBLE);
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}
