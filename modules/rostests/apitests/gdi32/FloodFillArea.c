/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         ExtFloodFill fills the connected area of the start pixel, for small and larger bitmaps
 */

#include "precomp.h"

#define COL_BACK    RGB(255, 255, 255)
#define COL_FILL    RGB(0, 0, 0)
#define COL_OTHER   RGB(255, 0, 0)

static HBITMAP CreateDib(LONG cx, LONG cy, WORD cBits)
{
    struct { BITMAPINFOHEADER h; RGBQUAD argb[256]; } bmi;
    PVOID pv;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.h.biSize = sizeof(bmi.h);
    bmi.h.biWidth = cx;
    bmi.h.biHeight = -cy;
    bmi.h.biPlanes = 1;
    bmi.h.biBitCount = cBits;
    bmi.h.biClrUsed = (cBits <= 8) ? 3 : 0;
    bmi.argb[1].rgbRed = bmi.argb[1].rgbGreen = bmi.argb[1].rgbBlue = 255;
    bmi.argb[2].rgbRed = 255;
    return CreateDIBSection(NULL, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &pv, NULL, 0);
}

static void PaintWhite(HDC hdc, LONG x, LONG y, LONG cx, LONG cy)
{
    HGDIOBJ hOldBrush = SelectObject(hdc, GetStockObject(WHITE_BRUSH));

    PatBlt(hdc, x, y, cx, cy, PATCOPY);
    SelectObject(hdc, hOldBrush);
}

static ULONG CountColor(HDC hdc, LONG cx, LONG cy, COLORREF cr)
{
    LONG x, y;
    ULONG c = 0;

    for (y = 0; y < cy; y++)
        for (x = 0; x < cx; x++)
            c += (GetPixel(hdc, x, y) == cr);
    return c;
}

static void Test_Fill(LONG cx, LONG cy, WORD cBits, UINT uType)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDib(cx, cy, cBits);
    HGDIOBJ hOldBitmap = SelectObject(hdc, hbm), hOldBrush = SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    ULONG cWall = 0, c;
    LONG x, y;
    BOOL ret;

    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    PatBlt(hdc, 0, 0, cx, cy, PATCOPY);
    SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    if (cx >= 16)
    {
        /* A wall from top to bottom in the middle. It has the colour of the brush, so it is the border as well */
        x = cx / 2;
        PatBlt(hdc, x, 0, 1, cy, BLACKNESS);
        cWall = cy;
        /* Walls with a gap at the left of it: the area winds */
        for (y = 2; y + 1 < cy; y += 4)
        {
            PatBlt(hdc, 0, y, x - 1, 1, BLACKNESS);
            cWall += x - 1;
            if (y + 2 < cy)
            {
                PatBlt(hdc, 1, y + 2, x - 1, 1, BLACKNESS);
                cWall += x - 1;
            }
        }
        ret = ExtFloodFill(hdc, 0, 0, uType == FLOODFILLSURFACE ? COL_BACK : COL_FILL, uType);
        ok(ret == TRUE, "%ldx%ld, %u bpp, type %u: failed\n", cx, cy, cBits, uType);
        c = CountColor(hdc, cx, cy, COL_FILL);
        ok(c == (ULONG)(x + 1) * cy, "%ldx%ld, %u bpp, type %u: %lu pixels, expected %lu\n", cx, cy, cBits, uType, c, (ULONG)(x + 1) * cy);
        ok(cWall < c, "%lu pixels in the walls\n", cWall);
    }
    else
    {
        ret = ExtFloodFill(hdc, cx - 1, cy - 1, uType == FLOODFILLSURFACE ? COL_BACK : COL_FILL, uType);
        ok(ret == TRUE, "%ldx%ld, %u bpp, type %u: failed\n", cx, cy, cBits, uType);
        c = CountColor(hdc, cx, cy, COL_FILL);
        ok(c == (ULONG)cx * cy, "%ldx%ld, %u bpp, type %u: %lu pixels\n", cx, cy, cBits, uType, c);
    }

    /* The start pixel does not belong to an area now, and one outside the bitmap never does */
    ret = ExtFloodFill(hdc, 0, 0, uType == FLOODFILLSURFACE ? COL_BACK : COL_FILL, uType);
    ok(ret == FALSE, "%ldx%ld, %u bpp, type %u: filled twice\n", cx, cy, cBits, uType);
    ret = ExtFloodFill(hdc, cx, 0, COL_BACK, uType);
    ok(ret == FALSE, "%ldx%ld, %u bpp, type %u: filled from outside\n", cx, cy, cBits, uType);

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldBitmap);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

/* The brush has neither the colour of the area nor that of the border */
static void Test_OtherBrush(LONG cx, LONG cy, WORD cBits, UINT uType)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDib(cx, cy, cBits);
    HBRUSH hbr = CreateSolidBrush(COL_OTHER);
    HGDIOBJ hOldBitmap = SelectObject(hdc, hbm), hOldBrush = SelectObject(hdc, hbr);
    COLORREF cr = (uType == FLOODFILLSURFACE) ? COL_BACK : COL_FILL;
    ULONG c;
    BOOL ret;

    /* The whole bitmap */
    PaintWhite(hdc, 0, 0, cx, cy);
    ret = ExtFloodFill(hdc, 0, 0, cr, uType);
    ok(ret == TRUE, "%ldx%ld, %u bpp, type %u: failed\n", cx, cy, cBits, uType);
    c = CountColor(hdc, cx, cy, COL_OTHER);
    ok(c == (ULONG)cx * cy, "%ldx%ld, %u bpp, type %u: %lu pixels\n", cx, cy, cBits, uType, c);

    /* Filled again: this is still no border, but it is another surface */
    ret = ExtFloodFill(hdc, 0, 0, cr, uType);
    ok(ret == (uType == FLOODFILLBORDER), "%ldx%ld, %u bpp, type %u: %d the second time\n", cx, cy, cBits, uType, ret);
    c = CountColor(hdc, cx, cy, COL_OTHER);
    ok(c == (ULONG)cx * cy, "%ldx%ld, %u bpp, type %u: %lu pixels the second time\n", cx, cy, cBits, uType, c);

    if (cx >= 5 && cy >= 5)
    {
        /* A line with the colour of the brush through the area: the border fill goes over it, the surface fill does not */
        PaintWhite(hdc, 0, 0, cx, cy);
        PatBlt(hdc, 0, 2, cx, 1, PATCOPY);
        ret = ExtFloodFill(hdc, 0, 0, cr, uType);
        ok(ret == TRUE, "%ldx%ld, %u bpp, type %u: failed\n", cx, cy, cBits, uType);
        c = CountColor(hdc, cx, cy, COL_OTHER);
        ok(c == (ULONG)cx * (uType == FLOODFILLBORDER ? cy : 3), "%ldx%ld, %u bpp, type %u: %lu pixels with a line\n", cx, cy,
           cBits, uType, c);

        /* A wall from top to bottom */
        PaintWhite(hdc, 0, 0, cx, cy);
        PatBlt(hdc, cx / 2, 0, 1, cy, BLACKNESS);
        ret = ExtFloodFill(hdc, 0, cy - 1, cr, uType);
        ok(ret == TRUE, "%ldx%ld, %u bpp, type %u: failed\n", cx, cy, cBits, uType);
        c = CountColor(hdc, cx, cy, COL_OTHER);
        ok(c == (ULONG)(cx / 2) * cy, "%ldx%ld, %u bpp, type %u: %lu pixels before the wall\n", cx, cy, cBits, uType, c);
        c = CountColor(hdc, cx, cy, COL_FILL);
        ok(c == (ULONG)cy, "%ldx%ld, %u bpp, type %u: %lu pixels in the wall\n", cx, cy, cBits, uType, c);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldBitmap);
    DeleteObject(hbr);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

/* An area of cxHole x cyHole pixels inside a border, with a brush of each colour */
static void Test_Hole(LONG cxHole, LONG cyHole, WORD cBits, UINT uType)
{
    static const COLORREF acr[] = { COL_BACK, COL_FILL, COL_OTHER };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDib(10, 10, cBits);
    HGDIOBJ hOldBitmap = SelectObject(hdc, hbm), hOldBrush;
    HBRUSH hbr;
    ULONG i, c, cExpected = cxHole * cyHole;
    BOOL ret;

    for (i = 0; i < _countof(acr); i++)
    {
        PatBlt(hdc, 0, 0, 10, 10, BLACKNESS);
        PaintWhite(hdc, 4, 4, cxHole, cyHole);
        hbr = CreateSolidBrush(acr[i]);
        hOldBrush = SelectObject(hdc, hbr);
        ret = ExtFloodFill(hdc, 4, 4, uType == FLOODFILLSURFACE ? COL_BACK : COL_FILL, uType);
        ok(ret == TRUE, "%ldx%ld, %u bpp, type %u, brush %06lx: failed\n", cxHole, cyHole, cBits, uType, acr[i]);
        c = CountColor(hdc, 10, 10, acr[i]);
        ok(c == (acr[i] == COL_FILL ? 100 : cExpected), "%ldx%ld, %u bpp, type %u, brush %06lx: %lu pixels\n", cxHole, cyHole,
           cBits, uType, acr[i], c);
        ok(GetPixel(hdc, 4, 4) == acr[i], "%ldx%ld, %u bpp, type %u, brush %06lx: the start is not filled\n", cxHole, cyHole,
           cBits, uType, acr[i]);
        SelectObject(hdc, hOldBrush);
        DeleteObject(hbr);
    }

    SelectObject(hdc, hOldBitmap);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

/* Only what is in the clip region is filled */
static void Test_Clip(void)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDib(40, 40, 32);
    HGDIOBJ hOldBitmap = SelectObject(hdc, hbm), hOldBrush = SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    ULONG c;

    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    PatBlt(hdc, 0, 0, 40, 40, PATCOPY);
    SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    IntersectClipRect(hdc, 10, 20, 15, 23);
    ok(ExtFloodFill(hdc, 9, 20, COL_BACK, FLOODFILLSURFACE) == FALSE, "filled from outside of the clip region\n");
    ok(ExtFloodFill(hdc, 10, 20, COL_BACK, FLOODFILLSURFACE) == TRUE, "failed\n");
    SelectClipRgn(hdc, NULL);
    c = CountColor(hdc, 40, 40, COL_FILL);
    ok(c == 5 * 3, "%lu pixels\n", c);
    ok(GetPixel(hdc, 10, 20) == COL_FILL && GetPixel(hdc, 14, 22) == COL_FILL, "the corners are not filled\n");
    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldBitmap);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

START_TEST(FloodFillArea)
{
    static const SIZE aSizes[] = { { 1, 1 }, { 2, 1 }, { 1, 2 }, { 3, 1 }, { 1, 3 }, { 2, 2 }, { 5, 7 }, { 16, 16 }, { 100, 61 }, { 400, 300 } };
    static const SIZE aHoles[] = { { 1, 1 }, { 2, 1 }, { 1, 2 }, { 2, 2 }, { 3, 2 } };
    static const WORD acBits[] = { 4, 8, 16, 24, 32 };
    ULONG i, j;

    for (i = 0; i < _countof(aSizes); i++)
    {
        for (j = 0; j < _countof(acBits); j++)
        {
            Test_Fill(aSizes[i].cx, aSizes[i].cy, acBits[j], FLOODFILLSURFACE);
            Test_Fill(aSizes[i].cx, aSizes[i].cy, acBits[j], FLOODFILLBORDER);
            Test_OtherBrush(aSizes[i].cx, aSizes[i].cy, acBits[j], FLOODFILLSURFACE);
            Test_OtherBrush(aSizes[i].cx, aSizes[i].cy, acBits[j], FLOODFILLBORDER);
        }
    }
    for (i = 0; i < _countof(aHoles); i++)
    {
        for (j = 0; j < _countof(acBits); j++)
        {
            Test_Hole(aHoles[i].cx, aHoles[i].cy, acBits[j], FLOODFILLSURFACE);
            Test_Hole(aHoles[i].cx, aHoles[i].cy, acBits[j], FLOODFILLBORDER);
        }
    }
    Test_Clip();
}
