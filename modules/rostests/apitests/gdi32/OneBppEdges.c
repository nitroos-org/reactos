/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Drawing on 1 bpp stays inside of its rectangle and gives the picture that the same drawing gives on 32 bpp
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045): a pattern filled into 5,4-50,40 of a 1 bpp bitmap changes nothing left of x = 5.
 * The raster operations are compared with 32 bpp, where the pixels are not packed.
 */

#include "precomp.h"

#define W 112
#define H 12

enum { TRUECOLOR, DIB, DDB, TARGET_COUNT };
static const char *g_target[TARGET_COUNT] = { "32 bpp", "1 bpp DIB section", "monochrome bitmap" };

enum { BLACK, WHITE, PATTERN_8, PATTERN_12, BRUSH_COUNT };
static const char *g_brush[BRUSH_COUNT] = { "black", "white", "8 pixel pattern", "12 pixel pattern" };

static HBITMAP CreateTarget(int target)
{
    struct { BITMAPINFOHEADER bih; RGBQUAD color[2]; } bmi =
        { { sizeof(BITMAPINFOHEADER), W, -H, 1, target == TRUECOLOR ? 32 : 1, BI_RGB }, { { 0, 0, 0 }, { 255, 255, 255 } } };
    void *bits;

    if (target == DDB)
        return CreateBitmap(W, H, 1, 1, NULL);
    return CreateDIBSection(NULL, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
}

static HBRUSH CreateTestBrush(int brush)
{
    static const WORD narrow[8] = { 0x01, 0x03, 0x07, 0x0F, 0x1F, 0x3E, 0x7C, 0xEF };
    static const WORD wide[12] = { 0x1001, 0xF0C0, 0x1007, 0x300F, 0xF01F, 0x103E, 0x507C, 0x10EF, 0xF055, 0x0080, 0x9055, 0x6080 };
    int size = brush == PATTERN_8 ? 8 : 12;
    HBITMAP hbm;
    HBRUSH hbr;

    if (brush < PATTERN_8)
        return CreateSolidBrush(brush == WHITE ? RGB(255, 255, 255) : RGB(0, 0, 0));
    hbm = CreateBitmap(size, size, 1, 1, brush == PATTERN_8 ? narrow : wide);
    hbr = CreatePatternBrush(hbm);
    DeleteObject(hbm);
    return hbr;
}

START_TEST(OneBppEdges)
{
    static const DWORD rop[] = { PATCOPY, PATINVERT, DSTINVERT, SRCAND, SRCPAINT, SRCINVERT, NOTSRCCOPY, MERGECOPY, SRCERASE };
    static const int width[] = { 1, 7, 32, 45, 77 };
    HDC hdc[TARGET_COUNT], hdcSource[TARGET_COUNT];
    HBITMAP hbm[TARGET_COUNT], hbmSource[TARGET_COUNT], hbmOld = NULL;
    int target, brush, left, x, y;
    unsigned int r, w;

    for (target = 0; target < TARGET_COUNT; target++)
    {
        hdc[target] = CreateCompatibleDC(NULL);
        hdcSource[target] = CreateCompatibleDC(NULL);
        hbm[target] = CreateTarget(target);
        hbmSource[target] = CreateTarget(target);
        ok(hbm[target] != NULL && hbmSource[target] != NULL, "No bitmap\n");
        hbmOld = SelectObject(hdc[target], hbm[target]);
        SelectObject(hdcSource[target], hbmSource[target]);

        PatBlt(hdcSource[target], 0, 0, W, H, WHITENESS);
        for (y = 0; y < H; y++)
        {
            for (x = y * 7 % 11; x < W; x += 9 + y)
                PatBlt(hdcSource[target], x, y, 3 + y / 2, 1, BLACKNESS);
        }
    }

    for (brush = 0; brush < BRUSH_COUNT; brush++)
    {
        HBRUSH hbr = CreateTestBrush(brush);
        HGDIOBJ hbrOld[TARGET_COUNT];

        for (target = 0; target < TARGET_COUNT; target++)
            hbrOld[target] = SelectObject(hdc[target], hbr);

        for (r = 0; r < _countof(rop); r++)
        {
            int wrong[TARGET_COUNT] = { 0 }, outside[TARGET_COUNT] = { 0 };

            for (left = 0; left < 34; left += 1 + left / 10)
            {
                for (w = 0; w < _countof(width); w++)
                {
                    for (target = 0; target < TARGET_COUNT; target++)
                    {
                        PatBlt(hdc[target], 0, 0, W, H, WHITENESS);
                        PatBlt(hdc[target], 13, 0, 11, H, BLACKNESS);
                        PatBlt(hdc[target], 60, 0, 21, H, BLACKNESS);
                        BitBlt(hdc[target], left, 2, width[w], 3, hdcSource[target], 2, 1, rop[r]);
                    }
                    for (y = 1; y < 6; y++)
                    {
                        for (x = 0; x < W; x++)
                        {
                            BOOL inside = x >= left && x < left + width[w] && y >= 2 && y < 5;
                            COLORREF want = GetPixel(hdc[TRUECOLOR], x, y);

                            for (target = DIB; target < TARGET_COUNT; target++)
                            {
                                if (GetPixel(hdc[target], x, y) != want)
                                    inside ? wrong[target]++ : outside[target]++;
                            }
                        }
                    }
                }
            }
            for (target = DIB; target < TARGET_COUNT; target++)
            {
                ok(wrong[target] == 0, "%s, %s, operation 0x%lx: %d wrong pixels inside\n", g_target[target], g_brush[brush],
                   rop[r], wrong[target]);
                ok(outside[target] == 0, "%s, %s, operation 0x%lx: %d pixels changed outside\n", g_target[target], g_brush[brush],
                   rop[r], outside[target]);
            }
        }
        for (target = 0; target < TARGET_COUNT; target++)
            SelectObject(hdc[target], hbrOld[target]);
        DeleteObject(hbr);
    }

    for (target = 0; target < TARGET_COUNT; target++)
    {
        SelectObject(hdc[target], hbmOld);
        SelectObject(hdcSource[target], hbmOld);
        DeleteObject(hbm[target]);
        DeleteObject(hbmSource[target]);
        DeleteDC(hdc[target]);
        DeleteDC(hdcSource[target]);
    }
}
