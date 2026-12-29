/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A positive brush origin moves a pattern to the right and down on bitmaps of every depth
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) on 1, 4 and 32 bpp: the pixel at x,y is the one at (x - origin x, y - origin y) of
 * the pattern.
 */

#include "precomp.h"

#define W 80
#define H 20

START_TEST(PatternBrushDirection)
{
    static const WORD rows[8] = { 0x01, 0x03, 0x07, 0x0F, 0x1F, 0x3E, 0x7C, 0xEF };
    static const int depths[] = { 0, 1, 4, 32 }; /* 0 is a monochrome bitmap */
    static const POINT origin[] = { { 0, 0 }, { 1, 0 }, { 3, 0 }, { 7, 0 }, { 0, 1 }, { 0, 2 }, { 5, 3 }, { 6, 7 } };
    static const int left[] = { 0, 5, 33 };
    HBITMAP hbmPattern = CreateBitmap(8, 8, 1, 1, rows);
    HBRUSH hbr = CreatePatternBrush(hbmPattern);
    unsigned int d, o, l;
    int x, y;

    ok(hbr != NULL, "No brush\n");
    for (d = 0; d < _countof(depths); d++)
    {
        struct { BITMAPINFOHEADER bih; RGBQUAD color[16]; } bmi =
            { { sizeof(BITMAPINFOHEADER), W, -H, 1, depths[d], BI_RGB }, { { 0, 0, 0 }, { 255, 255, 255 } } };
        HDC hdc = CreateCompatibleDC(NULL);
        HGDIOBJ hbmOld, hbrOld;
        HBITMAP hbm;
        void *bits;

        if (depths[d] == 0)
            hbm = CreateBitmap(W, H, 1, 1, NULL);
        else
            hbm = CreateDIBSection(NULL, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ok(hbm != NULL, "%d bpp: no bitmap\n", depths[d]);
        hbmOld = SelectObject(hdc, hbm);
        hbrOld = SelectObject(hdc, hbr);
        SetTextColor(hdc, RGB(0, 0, 0));
        SetBkColor(hdc, RGB(255, 255, 255));

        for (o = 0; o < _countof(origin); o++)
        {
            ok(SetBrushOrgEx(hdc, origin[o].x, origin[o].y, NULL), "SetBrushOrgEx failed\n");
            for (l = 0; l < _countof(left); l++)
            {
                int wrong = 0;

                PatBlt(hdc, 0, 0, W, H, WHITENESS);
                ok(PatBlt(hdc, left[l], 2, 45, 13, PATCOPY), "PatBlt failed\n");
                for (y = 2; y < 15; y++)
                {
                    for (x = left[l]; x < left[l] + 45; x++)
                    {
                        BOOL white = (rows[(y - origin[o].y) & 7] >> (7 - ((x - origin[o].x) & 7))) & 1;

                        wrong += GetPixel(hdc, x, y) != (white ? RGB(255, 255, 255) : RGB(0, 0, 0));
                    }
                }
                ok(wrong == 0, "%d bpp, origin %ld,%ld, left edge %d: %d wrong pixels\n", depths[d], origin[o].x, origin[o].y,
                   left[l], wrong);
            }
        }
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdc);
    }
    DeleteObject(hbr);
    DeleteObject(hbmPattern);
}
