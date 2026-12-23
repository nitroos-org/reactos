/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for one pixel wide GDI+ lines and PixelOffsetMode
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

#define SIZE 21

/* A rectangle outline from pixel 0 to pixel SIZE - 1, given as pixel centres */
static void
TestOutline(PixelOffsetMode Mode, GpUnit PenUnit, REAL Shift)
{
    static const INT Probe[] = { 0, 1, SIZE - 2, SIZE - 1 };
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    GpPen *Pen = NULL;
    GpStatus Status;
    INT i;

    Status = GdipCreateBitmapFromScan0(SIZE, SIZE, 0, PixelFormat32bppARGB, NULL, &Bitmap);
    ok_int(Status, Ok);
    Status = GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics);
    ok_int(Status, Ok);
    Status = GdipCreatePen1(0xff000000, 1.0f, PenUnit, &Pen);
    ok_int(Status, Ok);

    ok_int(GdipSetPixelOffsetMode(Graphics, Mode), Ok);
    ok_int(GdipTranslateWorldTransform(Graphics, Shift, Shift, MatrixOrderPrepend), Ok);
    ok_int(GdipDrawRectangle(Graphics, Pen, 0.0f, 0.0f, SIZE - 1, SIZE - 1), Ok);

    for (i = 0; i < _countof(Probe); i++)
    {
        BOOL Inked = (Probe[i] == 0 || Probe[i] == SIZE - 1);
        ARGB Expected = Inked ? 0xff000000 : 0;
        ARGB Color;

        Color = 0xdeadbeef;
        ok_int(GdipBitmapGetPixel(Bitmap, Probe[i], SIZE / 2, &Color), Ok);
        ok(Color == Expected, "mode %d, unit %d: column %d is %08lx, expected %08lx\n",
           Mode, PenUnit, Probe[i], Color, Expected);

        Color = 0xdeadbeef;
        ok_int(GdipBitmapGetPixel(Bitmap, SIZE / 2, Probe[i], &Color), Ok);
        ok(Color == Expected, "mode %d, unit %d: row %d is %08lx, expected %08lx\n",
           Mode, PenUnit, Probe[i], Color, Expected);
    }

    GdipDeletePen(Pen);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
}

START_TEST(PixelOffset)
{
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token;

    ok_int(GdiplusStartup(&Token, &Input, NULL), Ok);

    /* Pixel centres at integer coordinates */
    TestOutline(PixelOffsetModeDefault, UnitWorld, 0.0f);
    TestOutline(PixelOffsetModeNone, UnitPixel, 0.0f);
    TestOutline(PixelOffsetModeHighSpeed, UnitWorld, 0.0f);

    /* Pixel centres half way between integer coordinates */
    TestOutline(PixelOffsetModeHalf, UnitWorld, 0.5f);
    TestOutline(PixelOffsetModeHalf, UnitPixel, 0.5f);
    TestOutline(PixelOffsetModeHighQuality, UnitWorld, 0.5f);

    GdiplusShutdown(Token);
}
