/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for playing back what gdiplus records into an EMF+ metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

#define SIDE 200

#define CHECK(x) do { GpStatus s_ = (x); ok(s_ == Ok, "status %d\n", s_); } while (0)

static void
DrawShapes(GpGraphics *Graphics)
{
    GpSolidFill *Brush = NULL;
    GpPen *Pen = NULL;

    CHECK(GdipCreateSolidFill(0xff0000ff, &Brush));
    CHECK(GdipCreatePen1(0xff000000, 6.0f, UnitPixel, &Pen));
    CHECK(GdipFillRectangle(Graphics, (GpBrush *)Brush, 10.0f, 10.0f, 60.0f, 40.0f));
    CHECK(GdipDrawRectangle(Graphics, Pen, 100.0f, 20.0f, 80.0f, 50.0f));
    CHECK(GdipDrawLine(Graphics, Pen, 10.0f, 100.0f, 180.0f, 100.0f));
    CHECK(GdipFillRectangle(Graphics, (GpBrush *)Brush, 150.0f, 150.0f, 40.0f, 40.0f));
    GdipDeletePen(Pen);
    GdipDeleteBrush((GpBrush *)Brush);
}

static void
Read(GpBitmap *Bitmap, ARGB *Pixels)
{
    INT x, y;

    for (y = 0; y < SIDE; y++)
        for (x = 0; x < SIDE; x++)
            GdipBitmapGetPixel(Bitmap, x, y, &Pixels[y * SIDE + x]);
}

/* A recording loaded again from its enhanced metafile draws what was drawn into it */
static void
TestReload(HDC Reference, EmfType Type, void (*Drawing)(GpGraphics *), const char *Name,
           ARGB *Direct, ARGB *Played)
{
    GpRectF Frame = { 0.0f, 0.0f, SIDE, SIDE };
    GpMetafile *Metafile = NULL, *Loaded = NULL;
    GpGraphics *Graphics = NULL, *Recording = NULL;
    GpBitmap *Bitmap = NULL;
    MetafileHeader Header;
    HENHMETAFILE Emf = NULL;
    INT i, Different = 0;

    CHECK(GdipCreateBitmapFromScan0(SIDE, SIDE, 0, PixelFormat32bppARGB, NULL, &Bitmap));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics));
    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    Drawing(Graphics);
    Read(Bitmap, Direct);

    CHECK(GdipRecordMetafile(Reference, Type, &Frame, MetafileFrameUnitPixel, L"shapes", &Metafile));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Metafile, &Recording));
    Drawing(Recording);
    CHECK(GdipDeleteGraphics(Recording));

    CHECK(GdipGetHemfFromMetafile(Metafile, &Emf));
    CHECK(GdipCreateMetafileFromEmf(Emf, TRUE, &Loaded));
    CHECK(GdipGetMetafileHeaderFromMetafile(Loaded, &Header));
    ok(Header.EmfPlusFlags == 1, "type %d: flags %#x\n", Type, Header.EmfPlusFlags);

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    CHECK(GdipDrawImageRect(Graphics, (GpImage *)Loaded, 0, 0, SIDE, SIDE));
    Read(Bitmap, Played);

    if (Drawing == DrawShapes)
    {
        for (i = 0; i < SIDE * SIDE; i++)
            if (Direct[i] != Played[i])
                Different++;
        ok(!Different, "%s, type %d: %d pixels differ after playback\n", Name, Type, Different);
    }
    else
    {
        /* The middle of every quarter of both images. The edges are left alone: the frame of a
         * recording is kept in 0.01 mm, which can move an image by a fraction of a pixel. */
        static const POINT Middles[] =
        {
            { 30, 37 }, { 50, 37 }, { 30, 52 }, { 50, 52 },
            { 110, 127 }, { 130, 127 }, { 110, 142 }, { 130, 142 },
        };

        for (i = 0; i < ARRAYSIZE(Middles); i++)
        {
            INT At = Middles[i].y * SIDE + Middles[i].x;

            ok(Direct[At] != 0xffffffff && Direct[At] == Played[At], "type %d, %ld,%ld: direct %#lx, played %#lx\n",
               Type, Middles[i].x, Middles[i].y, Direct[At], Played[At]);
        }
    }
    /* the far corner of the last rectangle, where a shrunk picture does not reach */
    ok(Played[188 * SIDE + 188] == 0xff0000ff, "type %d: pixel %#lx\n", Type, Played[188 * SIDE + 188]);

    GdipDisposeImage((GpImage *)Loaded);
    GdipDisposeImage((GpImage *)Metafile);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
}

/* A 40 x 30 image with a different colour in every quarter */
static void
DrawImages(GpGraphics *Graphics)
{
    static ARGB Bits[30 * 40];
    GpBitmap *Image = NULL;
    GpSolidFill *Brush = NULL;
    INT x, y;

    for (y = 0; y < 30; y++)
        for (x = 0; x < 40; x++)
            Bits[y * 40 + x] = x < 20 ? (y < 15 ? 0xffff0000 : 0xff00ff00) : (y < 15 ? 0xff0000ff : 0xff000000);
    CHECK(GdipCreateBitmapFromScan0(40, 30, 40 * sizeof(ARGB), PixelFormat32bppARGB, (BYTE *)Bits, &Image));
    CHECK(GdipDrawImageRectI(Graphics, (GpImage *)Image, 20, 30, 40, 30));
    CHECK(GdipDrawImageRectRectI(Graphics, (GpImage *)Image, 100, 120, 40, 30, 0, 0, 40, 30, UnitPixel,
                                 NULL, NULL, NULL));
    CHECK(GdipCreateSolidFill(0xff0000ff, &Brush));
    CHECK(GdipFillRectangle(Graphics, (GpBrush *)Brush, 150.0f, 150.0f, 40.0f, 40.0f));
    GdipDeleteBrush((GpBrush *)Brush);
    GdipDisposeImage((GpImage *)Image);
}

START_TEST(EmfPlusPlayback)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    ARGB *Direct, *Played;
    HDC Reference;

    CHECK(GdiplusStartup(&Token, &Input, NULL));
    Reference = CreateCompatibleDC(NULL);
    Direct = HeapAlloc(GetProcessHeap(), 0, SIDE * SIDE * sizeof(ARGB));
    Played = HeapAlloc(GetProcessHeap(), 0, SIDE * SIDE * sizeof(ARGB));

    TestReload(Reference, EmfTypeEmfPlusOnly, DrawShapes, "shapes", Direct, Played);
    TestReload(Reference, EmfTypeEmfPlusDual, DrawShapes, "shapes", Direct, Played);
    TestReload(Reference, EmfTypeEmfPlusOnly, DrawImages, "images", Direct, Played);
    TestReload(Reference, EmfTypeEmfPlusDual, DrawImages, "images", Direct, Played);

    HeapFree(GetProcessHeap(), 0, Played);
    HeapFree(GetProcessHeap(), 0, Direct);
    DeleteDC(Reference);
    GdiplusShutdown(Token);
}
