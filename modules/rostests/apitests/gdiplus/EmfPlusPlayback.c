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
TestReload(HDC Reference, EmfType Type, ARGB *Direct, ARGB *Played)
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
    DrawShapes(Graphics);
    Read(Bitmap, Direct);

    CHECK(GdipRecordMetafile(Reference, Type, &Frame, MetafileFrameUnitPixel, L"shapes", &Metafile));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Metafile, &Recording));
    DrawShapes(Recording);
    CHECK(GdipDeleteGraphics(Recording));

    CHECK(GdipGetHemfFromMetafile(Metafile, &Emf));
    CHECK(GdipCreateMetafileFromEmf(Emf, TRUE, &Loaded));
    CHECK(GdipGetMetafileHeaderFromMetafile(Loaded, &Header));
    ok(Header.EmfPlusFlags == 1, "type %d: flags %#x\n", Type, Header.EmfPlusFlags);

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    CHECK(GdipDrawImageRect(Graphics, (GpImage *)Loaded, 0, 0, SIDE, SIDE));
    Read(Bitmap, Played);

    for (i = 0; i < SIDE * SIDE; i++)
        if (Direct[i] != Played[i])
            Different++;
    ok(!Different, "type %d: %d pixels differ after playback\n", Type, Different);
    /* the far corner of the last rectangle, where a shrunk picture does not reach */
    ok(Played[188 * SIDE + 188] == 0xff0000ff, "type %d: pixel %#lx\n", Type, Played[188 * SIDE + 188]);

    GdipDisposeImage((GpImage *)Loaded);
    GdipDisposeImage((GpImage *)Metafile);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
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

    TestReload(Reference, EmfTypeEmfPlusOnly, Direct, Played);
    TestReload(Reference, EmfTypeEmfPlusDual, Direct, Played);

    HeapFree(GetProcessHeap(), 0, Played);
    HeapFree(GetProcessHeap(), 0, Direct);
    DeleteDC(Reference);
    GdiplusShutdown(Token);
}
