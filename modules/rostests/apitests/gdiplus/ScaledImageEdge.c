/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A scaled image has its first row and column at every place it is drawn to
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * An image without transparent pixels is drawn to a transparent bitmap at (0,0) and at 90 other whole-pixel places.
 * What is drawn must not depend on the place, and the first row and the first column must be there.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

#define SIDE 200
#define PLACES 90

static const struct
{
    INT SourceWidth, SourceHeight, Width, Height;
} g_sizes[] =
{
    { 43, 55, 47, 62 },
    { 85, 55, 96, 62 },
    { 20, 30, 61, 77 },
    { 64, 48, 27, 35 },
};

static ARGB g_source[85 * 55], g_first[SIDE * SIDE], g_pixels[SIDE * SIDE];

static GpStatus DrawAt(GpBitmap *Image, INT Size, INT X, INT Y, BOOL Translate, ARGB *Pixels)
{
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    GpStatus Status;

    memset(Pixels, 0, SIDE * SIDE * sizeof(*Pixels));
    GdipCreateBitmapFromScan0(SIDE, SIDE, SIDE * sizeof(*Pixels), PixelFormat32bppARGB, (BYTE *)Pixels, &Bitmap);
    GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics);
    if (Translate)
        GdipTranslateWorldTransform(Graphics, (REAL)X, (REAL)Y, MatrixOrderPrepend);
    Status = GdipDrawImageRectRectI(Graphics, (GpImage *)Image, Translate ? 0 : X, Translate ? 0 : Y,
                                    g_sizes[Size].Width, g_sizes[Size].Height,
                                    0, 0, g_sizes[Size].SourceWidth, g_sizes[Size].SourceHeight,
                                    UnitPixel, NULL, NULL, NULL);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
    return Status;
}

static BOOL Near(ARGB a, ARGB b)
{
    int i;

    for (i = 0; i < 32; i += 8)
    {
        if (abs((int)((a >> i) & 0xff) - (int)((b >> i) & 0xff)) > 2)
            return FALSE;
    }
    return TRUE;
}

static void TestSize(INT Size, BOOL Translate)
{
    INT w = g_sizes[Size].Width, h = g_sizes[Size].Height;
    INT i, x, y, NoRow = 0, NoColumn = 0, Different = 0, Place = -1;
    GpBitmap *Image = NULL;
    GpStatus Status;

    for (i = 0; i < ARRAYSIZE(g_source); i++)
        g_source[i] = 0xff000000 | (i * 7 % 200 + 40) * 0x010101;
    Status = GdipCreateBitmapFromScan0(g_sizes[Size].SourceWidth, g_sizes[Size].SourceHeight, g_sizes[Size].SourceWidth * sizeof(ARGB),
                                       PixelFormat32bppRGB, (BYTE *)g_source, &Image);
    ok(Status == Ok, "Size %d: GdipCreateBitmapFromScan0 returned %d\n", Size, Status);

    Status = DrawAt(Image, Size, 0, 0, FALSE, g_first);
    ok(Status == Ok, "Size %d: GdipDrawImageRectRectI returned %d\n", Size, Status);

    for (i = 1; i <= PLACES; i++)
    {
        INT Left = i, Top = (i * 37) % 91;
        BOOL RowMissing = TRUE, ColumnMissing = TRUE, Same = TRUE;

        DrawAt(Image, Size, Left, Top, Translate, g_pixels);
        for (x = 0; x < w; x++)
            RowMissing = RowMissing && !(g_pixels[Top * SIDE + Left + x] >> 24);
        for (y = 0; y < h; y++)
            ColumnMissing = ColumnMissing && !(g_pixels[(Top + y) * SIDE + Left] >> 24);
        for (y = 0; y < h; y++)
        {
            for (x = 0; x < w; x++)
                Same = Same && Near(g_pixels[(Top + y) * SIDE + Left + x], g_first[y * SIDE + x]);
        }
        NoRow += RowMissing;
        NoColumn += ColumnMissing;
        Different += !Same;
        if ((RowMissing || ColumnMissing || !Same) && Place < 0)
            Place = i;
    }
    ok(NoRow == 0, "Size %d, translate %d: no first row at %d of %d places\n", Size, Translate, NoRow, PLACES);
    ok(NoColumn == 0, "Size %d, translate %d: no first column at %d of %d places\n", Size, Translate, NoColumn, PLACES);
    ok(Different == 0, "Size %d, translate %d: another picture at %d of %d places, first at (%d,%d)\n",
       Size, Translate, Different, PLACES, Place, (Place * 37) % 91);
    GdipDisposeImage((GpImage *)Image);
}

START_TEST(ScaledImageEdge)
{
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token = 0;
    GpStatus Status = GdiplusStartup(&Token, &Input, NULL);
    INT i;

    ok(Status == Ok, "GdiplusStartup returned %d\n", Status);
    if (Status != Ok)
        return;
    for (i = 0; i < ARRAYSIZE(g_sizes); i++)
    {
        TestSize(i, FALSE);
        TestSize(i, TRUE);
    }
    GdiplusShutdown(Token);
}
