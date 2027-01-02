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

/* The same outline drawn to a DC. With 24 bits per pixel the line goes to GDI, with 32 it is drawn as on an image */
static void
TestOutlineDC(WORD BitCount, PixelOffsetMode Mode, GpUnit PenUnit, REAL Shift)
{
    static const INT Probe[] = { 0, 1, SIZE - 2, SIZE - 1 };
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, BitCount, BI_RGB } };
    INT Bytes = BitCount / 8, Pitch = (SIZE * Bytes + 3) & ~3;
    GpGraphics *Graphics = NULL;
    GpPen *Pen = NULL;
    HBITMAP hBitmap, hOld;
    BYTE *Bits = NULL;
    HDC hdc;
    INT i;

    hdc = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    ok(hdc && hBitmap, "No DC or bitmap\n");
    if (!hdc || !hBitmap)
    {
        DeleteObject(hBitmap);
        DeleteDC(hdc);
        return;
    }
    hOld = SelectObject(hdc, hBitmap);

    ok_int(GdipCreateFromHDC(hdc, &Graphics), Ok);
    ok_int(GdipCreatePen1(0xffffffff, 1.0f, PenUnit, &Pen), Ok);

    ok_int(GdipSetPixelOffsetMode(Graphics, Mode), Ok);
    ok_int(GdipTranslateWorldTransform(Graphics, Shift, Shift, MatrixOrderPrepend), Ok);
    ok_int(GdipDrawRectangle(Graphics, Pen, 0.0f, 0.0f, SIZE - 1, SIZE - 1), Ok);

    GdipDeletePen(Pen);
    GdipDeleteGraphics(Graphics);
    GdiFlush();

    for (i = 0; i < _countof(Probe); i++)
    {
        BYTE Expected = (Probe[i] == 0 || Probe[i] == SIZE - 1) ? 0xff : 0;
        BYTE Color;

        Color = Bits[SIZE / 2 * Pitch + Probe[i] * Bytes];
        ok(Color == Expected, "DC %d, mode %d, unit %d: column %d is %02x, expected %02x\n",
           BitCount, Mode, PenUnit, Probe[i], Color, Expected);

        Color = Bits[Probe[i] * Pitch + SIZE / 2 * Bytes];
        ok(Color == Expected, "DC %d, mode %d, unit %d: row %d is %02x, expected %02x\n",
           BitCount, Mode, PenUnit, Probe[i], Color, Expected);
    }

    SelectObject(hdc, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hdc);
}

START_TEST(PixelOffset)
{
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token;
    WORD BitCount;

    ok_int(GdiplusStartup(&Token, &Input, NULL), Ok);

    /* Pixel centres at integer coordinates */
    TestOutline(PixelOffsetModeDefault, UnitWorld, 0.0f);
    TestOutline(PixelOffsetModeNone, UnitPixel, 0.0f);
    TestOutline(PixelOffsetModeHighSpeed, UnitWorld, 0.0f);

    /* Pixel centres half way between integer coordinates */
    TestOutline(PixelOffsetModeHalf, UnitWorld, 0.5f);
    TestOutline(PixelOffsetModeHalf, UnitPixel, 0.5f);
    TestOutline(PixelOffsetModeHighQuality, UnitWorld, 0.5f);

    for (BitCount = 24; BitCount <= 32; BitCount += 8)
    {
        TestOutlineDC(BitCount, PixelOffsetModeDefault, UnitWorld, 0.0f);
        TestOutlineDC(BitCount, PixelOffsetModeNone, UnitPixel, 0.0f);
        TestOutlineDC(BitCount, PixelOffsetModeHighSpeed, UnitWorld, 0.0f);
        TestOutlineDC(BitCount, PixelOffsetModeHalf, UnitWorld, 0.5f);
        TestOutlineDC(BitCount, PixelOffsetModeHalf, UnitPixel, 0.5f);
        TestOutlineDC(BitCount, PixelOffsetModeHighQuality, UnitWorld, 0.5f);
    }

    GdiplusShutdown(Token);
}
