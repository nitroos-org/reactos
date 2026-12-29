/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for dashed pens drawn directly and played back from an EMF+ metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

#define SIDE 100

#define CHECK(x) do { GpStatus s_ = (x); ok(s_ == Ok, "status %d\n", s_); } while (0)

struct PenCase
{
    const char *Name;
    REAL Width;
    INT Count;              /* dash lengths; -1 is the custom style without any */
    REAL Dashes[4];
    BOOL Caps;              /* custom line caps */
};

static const struct PenCase Cases[] =
{
    { "two lengths, wide", 6.0f, 2, { 3.0f, 2.0f } },
    { "four lengths, wide", 4.0f, 4, { 5.0f, 2.0f, 1.0f, 2.0f } },
    { "three lengths, wide", 4.0f, 3, { 3.0f, 1.0f, 2.0f } },
    { "one length, wide", 6.0f, 1, { 2.0f } },
    { "two lengths, thin", 1.0f, 2, { 8.0f, 4.0f } },
    { "custom caps", 4.0f, 2, { 3.0f, 2.0f }, TRUE },
    { "no lengths, wide", 6.0f, -1 },
    { "no lengths, thin", 1.0f, -1 },
};

static GpPen *
MakePen(const struct PenCase *Case, GpCustomLineCap *Cap)
{
    GpPen *Pen = NULL;

    CHECK(GdipCreatePen1(0xff000000, Case->Width, UnitPixel, &Pen));
    if (Case->Count < 0)
        CHECK(GdipSetPenDashStyle(Pen, DashStyleCustom));
    else
        CHECK(GdipSetPenDashArray(Pen, Case->Dashes, Case->Count));
    if (Case->Caps)
    {
        CHECK(GdipSetPenCustomStartCap(Pen, Cap));
        CHECK(GdipSetPenCustomEndCap(Pen, Cap));
    }
    return Pen;
}

static void
Draw(GpGraphics *Graphics, GpPen *Pen)
{
    GpPointF Points[4] = { { 10, 15 }, { 90, 15 }, { 90, 45 }, { 20, 85 } };
    GpPath *Path = NULL;

    CHECK(GdipCreatePath(FillModeAlternate, &Path));
    CHECK(GdipAddPathLine2(Path, Points, 4));
    CHECK(GdipDrawPath(Graphics, Pen, Path));
    GdipDeletePath(Path);
}

static void
Read(GpBitmap *Bitmap, ARGB *Pixels)
{
    INT x, y;

    for (y = 0; y < SIDE; y++)
        for (x = 0; x < SIDE; x++)
            GdipBitmapGetPixel(Bitmap, x, y, &Pixels[y * SIDE + x]);
}

static INT
Compare(const ARGB *First, const ARGB *Second)
{
    INT i, Different = 0;

    for (i = 0; i < SIDE * SIDE; i++)
        if (First[i] != Second[i])
            Different++;
    return Different;
}

static void
TestPen(HDC Reference, const struct PenCase *Case, GpCustomLineCap *Cap, ARGB *Direct, ARGB *Played)
{
    GpRectF Frame = { 0.0f, 0.0f, SIDE, SIDE };
    GpMetafile *Metafile = NULL;
    GpGraphics *Graphics = NULL, *Recording = NULL;
    GpBitmap *Bitmap = NULL;
    GpPen *Pen = MakePen(Case, Cap);
    INT i, Painted = 0;

    CHECK(GdipCreateBitmapFromScan0(SIDE, SIDE, 0, PixelFormat32bppARGB, NULL, &Bitmap));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics));
    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    Draw(Graphics, Pen);
    Read(Bitmap, Direct);

    CHECK(GdipRecordMetafile(Reference, EmfTypeEmfPlusOnly, &Frame, MetafileFrameUnitPixel, L"pen", &Metafile));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Metafile, &Recording));
    Draw(Recording, Pen);
    CHECK(GdipDeleteGraphics(Recording));

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    CHECK(GdipDrawImageRect(Graphics, (GpImage *)Metafile, 0, 0, SIDE, SIDE));
    Read(Bitmap, Played);

    for (i = 0; i < SIDE * SIDE; i++)
        if (Direct[i] != 0xffffffff)
            Painted++;
    /* a thin line of dashes far below a pixel may be left empty */
    if (Case->Count < 0 || Case->Dashes[0] >= 1.0f)
        ok(Painted > 60, "%s: %d pixels painted directly\n", Case->Name, Painted);
    i = Compare(Direct, Played);
    ok(!i, "%s: %d pixels differ after playback\n", Case->Name, i);

    /* the third of three lengths runs on into the first one of the repeat */
    if (Case->Count == 3)
    {
        ok(Direct[15 * SIDE + 24] == 0xffffffff, "%s: the first gap is painted\n", Case->Name);
        ok(Direct[15 * SIDE + 30] == 0xff000000, "%s: the third dash is missing\n", Case->Name);
        ok(Direct[15 * SIDE + 40] == 0xff000000, "%s: the repeat does not follow on\n", Case->Name);
    }

    /* A pen with a pattern leaves gaps. One without draws what a solid pen
     * draws, and so does one whose single length runs on into itself. */
    if (!Case->Caps && (Case->Count < 0 || (Case->Dashes[0] >= 1.0f && Case->Dashes[0] < SIDE)))
    {
        GpPen *Solid = NULL;

        CHECK(GdipCreatePen1(0xff000000, Case->Width, UnitPixel, &Solid));
        CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
        Draw(Graphics, Solid);
        Read(Bitmap, Played);
        i = Compare(Direct, Played);
        ok((Case->Count < 0 || Case->Count == 1) == !i, "%s: %d pixels differ from a solid line\n", Case->Name, i);
        GdipDeletePen(Solid);
    }

    GdipDisposeImage((GpImage *)Metafile);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
    GdipDeletePen(Pen);
}

/* A graphics on a DC draws with a GDI pen */
static void
TestNoLengthsOnDC(void)
{
    static const struct PenCase Case = { "no lengths on a DC", 6.0f, -1 };
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), SIDE, -SIDE, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP Bitmap;
    GpGraphics *Graphics = NULL;
    GpPen *Pen;
    void *Bits;
    INT x, Painted = 0;

    Bitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    SelectObject(hdc, Bitmap);
    PatBlt(hdc, 0, 0, SIDE, SIDE, WHITENESS);

    Pen = MakePen(&Case, NULL);
    CHECK(GdipCreateFromHDC(hdc, &Graphics));
    Draw(Graphics, Pen);
    GdipDeleteGraphics(Graphics);

    for (x = 12; x < 88; x++)
        if (GetPixel(hdc, x, 15) == RGB(0, 0, 0))
            Painted++;
    ok(Painted == 76, "%d of 76 pixels of the first line are painted\n", Painted);

    GdipDeletePen(Pen);
    DeleteDC(hdc);
    DeleteObject(Bitmap);
}

/* Lengths far below a pixel and far beyond the line: drawing returns, and playback draws the same */
static void
TestExtremeLengths(HDC Reference, ARGB *Direct, ARGB *Played)
{
    static const struct PenCase Extreme[] =
    {
        { "tiny lengths, wide", 6.0f, 2, { 0.000001f, 0.000001f } },
        { "tiny lengths, thin", 1.0f, 2, { 0.000001f, 0.000001f } },
        { "huge lengths, wide", 6.0f, 2, { 2000000000.0f, 2000000000.0f } },
        { "huge lengths, thin", 1.0f, 2, { 2000000000.0f, 2000000000.0f } },
    };
    UINT i;

    for (i = 0; i < ARRAYSIZE(Extreme); i++)
        TestPen(Reference, &Extreme[i], NULL, Direct, Played);
}

START_TEST(EmfPlusPens)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    GpCustomLineCap *Cap = NULL;
    GpPath *CapPath = NULL;
    ARGB *Direct, *Played;
    HDC Reference;
    UINT i;

    CHECK(GdiplusStartup(&Token, &Input, NULL));
    Reference = CreateCompatibleDC(NULL);
    Direct = HeapAlloc(GetProcessHeap(), 0, SIDE * SIDE * sizeof(ARGB));
    Played = HeapAlloc(GetProcessHeap(), 0, SIDE * SIDE * sizeof(ARGB));

    CHECK(GdipCreatePath(FillModeAlternate, &CapPath));
    CHECK(GdipAddPathLine(CapPath, -1.0f, -1.0f, 0.0f, 1.0f));
    CHECK(GdipAddPathLine(CapPath, 0.0f, 1.0f, 1.0f, -1.0f));
    CHECK(GdipCreateCustomLineCap(NULL, CapPath, LineCapFlat, 0.0f, &Cap));

    for (i = 0; i < ARRAYSIZE(Cases); i++)
        TestPen(Reference, &Cases[i], Cap, Direct, Played);
    TestNoLengthsOnDC();
    TestExtremeLengths(Reference, Direct, Played);

    GdipDeleteCustomLineCap(Cap);
    GdipDeletePath(CapPath);
    HeapFree(GetProcessHeap(), 0, Played);
    HeapFree(GetProcessHeap(), 0, Direct);
    DeleteDC(Reference);
    GdiplusShutdown(Token);
}
