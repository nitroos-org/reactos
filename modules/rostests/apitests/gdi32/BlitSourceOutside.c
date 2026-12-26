/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PlgBlt and GdiTransparentBlt with a source rectangle that reaches out of the source bitmap
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045).
 */

#include "precomp.h"

#define CX_DST 40
#define CY_DST 30
#define CX_SRC 20
#define CY_SRC 16
#define X_DST 5
#define Y_DST 4

#define COL_DST RGB(0x20, 0x40, 0x60)

static const struct { const char *name; int cx, cy, xSrc, ySrc; } rects[] =
{
    { "one column too wide", 21, 16, 0, 0 },
    { "too wide and too high", 29, 24, 0, 0 },
    { "larger on all sides", 30, 24, -3, -2 },
};

/* The left and the right half in two colours, the last row and the last column white */
static COLORREF SourceColor(int x, int y)
{
    if (x == CX_SRC - 1 || y == CY_SRC - 1)
        return RGB(0xFF, 0xFF, 0xFF);
    return x < CX_SRC / 2 ? RGB(0xF0, 0x30, 0x10) : RGB(0x10, 0xE0, 0x50);
}

static HDC CreateSurface(int cx, int cy, HBITMAP *phbm)
{
    HDC hdcScreen = GetDC(NULL), hdc = CreateCompatibleDC(NULL);

    *phbm = CreateCompatibleBitmap(hdcScreen, cx, cy);
    SelectObject(hdc, *phbm);
    ReleaseDC(NULL, hdcScreen);
    return hdc;
}

static void Test(int i, BOOL bPlg)
{
    const char *func = bPlg ? "PlgBlt" : "GdiTransparentBlt";
    HBITMAP hbmDst, hbmSrc;
    HDC hdcDst = CreateSurface(CX_DST, CY_DST, &hbmDst), hdcSrc = CreateSurface(CX_SRC, CY_SRC, &hbmSrc);
    HBRUSH hbr = CreateSolidBrush(COL_DST);
    RECT rc = { 0, 0, CX_DST, CY_DST };
    int x, y, bad = 0, xBad = 0, yBad = 0;
    COLORREF colBad = 0;
    DWORD err;
    BOOL ret;

    FillRect(hdcDst, &rc, hbr);
    for (y = 0; y < CY_SRC; y++)
        for (x = 0; x < CX_SRC; x++)
            SetPixel(hdcSrc, x, y, SourceColor(x, y));

    SetLastError(0xBEEF);
    if (bPlg)
    {
        POINT apt[3] = { { X_DST, Y_DST }, { X_DST + rects[i].cx, Y_DST }, { X_DST, Y_DST + rects[i].cy } };

        ret = PlgBlt(hdcDst, apt, hdcSrc, rects[i].xSrc, rects[i].ySrc, rects[i].cx, rects[i].cy, NULL, 0, 0);
        ok(ret == TRUE, "%s, %s: returned %d\n", func, rects[i].name, ret);
    }
    else
    {
        ret = GdiTransparentBlt(hdcDst, X_DST, Y_DST, rects[i].cx, rects[i].cy,
                                hdcSrc, rects[i].xSrc, rects[i].ySrc, rects[i].cx, rects[i].cy, RGB(1, 2, 3));
        err = GetLastError();
        ok(ret == FALSE, "%s, %s: returned %d\n", func, rects[i].name, ret);
        ok(err == ERROR_INVALID_PARAMETER, "%s, %s: error %lu\n", func, rects[i].name, err);
    }

    /* PlgBlt draws the part of the source that exists, GdiTransparentBlt nothing */
    for (y = 0; y < CY_DST; y++)
    {
        for (x = 0; x < CX_DST; x++)
        {
            int xs = x - X_DST + rects[i].xSrc, ys = y - Y_DST + rects[i].ySrc;
            BOOL bDrawn = bPlg && xs >= 0 && ys >= 0 && xs < CX_SRC && ys < CY_SRC;
            COLORREF col = GetPixel(hdcDst, x, y);

            if (col != (bDrawn ? SourceColor(xs, ys) : COL_DST) && !bad++)
            {
                xBad = x;
                yBad = y;
                colBad = col;
            }
        }
    }
    ok(bad == 0, "%s, %s: %d wrong pixels, the first at %d,%d is %06lx\n", func, rects[i].name, bad, xBad, yBad, colBad);

    DeleteObject(hbr);
    DeleteDC(hdcDst);
    DeleteDC(hdcSrc);
    DeleteObject(hbmDst);
    DeleteObject(hbmSrc);
}

START_TEST(BlitSourceOutside)
{
    int i;

    for (i = 0; i < (int)_countof(rects); i++)
    {
        Test(i, TRUE);
        Test(i, FALSE);
    }
}
