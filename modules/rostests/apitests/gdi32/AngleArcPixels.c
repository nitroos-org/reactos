/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AngleArc(): the circle covers the pixels from x-r to x+r and from y-r to y+r
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (white one pixel pen, black 32 bpp DIB of 130 x 110, R2_COPYPEN, MoveToEx(20, 20) then
 * AngleArc(60, 50, 40, 0, sweep)): a sweep of 360 sets 306 pixels in the columns 20 to 100 and the rows 10 to 90 (the circle is 81
 * pixels across, from x-r to x+r and from y-r to y+r; the line to the start point is part of it), a sweep of 90 sets 136 pixels in
 * the columns 20 to 100 and the rows 10 to 50. Only the extent is asserted: the pixels of the arc itself differ from Windows
 * by one pixel (sweep 360: 307) and by a few (sweep 90: 145), as for ArcTo (see ArcFullSweep).
 */

#include "precomp.h"

#define BW 130
#define BH 110

static void Scan(const DWORD *bits, int *count, RECT *rc)
{
    int x, y;

    *count = 0;
    SetRect(rc, BW, BH, -1, -1);
    for (y = 0; y < BH; y++)
    {
        for (x = 0; x < BW; x++)
        {
            if (bits[y * BW + x] & 0xFFFFFF)
            {
                (*count)++;
                if (x < rc->left) rc->left = x;
                if (x > rc->right) rc->right = x;
                if (y < rc->top) rc->top = y;
                if (y > rc->bottom) rc->bottom = y;
            }
        }
    }
}

START_TEST(AngleArcPixels)
{
    BITMAPINFO bmi;
    DWORD *bits = NULL;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    int count;
    RECT rc;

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
    hpen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    hpenOld = SelectObject(hdc, hpen);
    SetROP2(hdc, R2_COPYPEN);

    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    MoveToEx(hdc, 20, 20, NULL);
    ok(AngleArc(hdc, 60, 50, 40, 0.0f, 360.0f), "AngleArc failed\n");
    GdiFlush();
    Scan(bits, &count, &rc);
    ok(rc.left == 20 && rc.right == 100 && rc.top == 10 && rc.bottom == 90, "AngleArc 360: extent %ld,%ld-%ld,%ld, expected 20,10-100,90\n",
       rc.left, rc.top, rc.right, rc.bottom);

    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    MoveToEx(hdc, 20, 20, NULL);
    ok(AngleArc(hdc, 60, 50, 40, 0.0f, 90.0f), "AngleArc failed\n");
    GdiFlush();
    Scan(bits, &count, &rc);
    ok(rc.left == 20 && rc.right == 100 && rc.top == 10 && rc.bottom == 50, "AngleArc 90: extent %ld,%ld-%ld,%ld, expected 20,10-100,50\n",
       rc.left, rc.top, rc.right, rc.bottom);

    /* The same from the centre of the circle: nothing of the left and top extent comes from the line to the start point */
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    MoveToEx(hdc, 60, 50, NULL);
    ok(AngleArc(hdc, 60, 50, 40, 0.0f, 360.0f), "AngleArc failed\n");
    GdiFlush();
    Scan(bits, &count, &rc);
    ok(rc.left == 20 && rc.right == 100 && rc.top == 10 && rc.bottom == 90, "AngleArc 360 from the centre: extent %ld,%ld-%ld,%ld, expected 20,10-100,90\n",
       rc.left, rc.top, rc.right, rc.bottom);

    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    MoveToEx(hdc, 60, 50, NULL);
    ok(AngleArc(hdc, 60, 50, 40, 90.0f, 360.0f), "AngleArc failed\n");
    GdiFlush();
    Scan(bits, &count, &rc);
    ok(rc.left == 20 && rc.right == 100 && rc.top == 10 && rc.bottom == 90, "AngleArc 360 from 90 degrees: extent %ld,%ld-%ld,%ld, expected 20,10-100,90\n",
       rc.left, rc.top, rc.right, rc.bottom);

    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}
