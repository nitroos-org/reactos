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

    /* Windows draws nothing directly with a 1 pixel pen that has the custom style and no
     * lengths (and a solid line on playback); ReactOS draws a solid line both times */
    if (Case->Count < 0 && Case->Width == 1.0f)
    {
        for (i = 0; i < SIDE * SIDE; i++)
            if (Direct[i] != 0xffffffff)
                Painted++;
        todo_ros ok(!Painted, "%s: %d pixels painted directly\n", Case->Name, Painted);
        GdipDisposeImage((GpImage *)Bitmap);
        GdipDeleteGraphics(Graphics);
        GdipDeletePen(Pen);
        return;
    }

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

struct Shape
{
    const char *Name;
    INT Count;
    GpPointF Points[4];
    BOOL Closed;
};

/* Each shape with a segment of length zero is followed by the same without it */
static const struct Shape Shapes[] =
{
    { "first point twice", 3, { { 20, 20 }, { 20, 20 }, { 80, 20 } } },
    { "line", 2, { { 20, 20 }, { 80, 20 } } },
    { "last point twice", 3, { { 20, 20 }, { 80, 20 }, { 80, 20 } } },
    { "line", 2, { { 20, 20 }, { 80, 20 } } },
    { "corner twice", 4, { { 20, 20 }, { 80, 20 }, { 80, 20 }, { 80, 80 } } },
    { "corner", 3, { { 20, 20 }, { 80, 20 }, { 80, 80 } } },
    { "polygon back to its start", 4, { { 20, 20 }, { 80, 20 }, { 80, 80 }, { 20, 20 } }, TRUE },
    { "polygon", 3, { { 20, 20 }, { 80, 20 }, { 80, 80 } }, TRUE },
    { "one point twice", 2, { { 50, 50 }, { 50, 50 } } },
};

static GpPath *
MakeShape(const struct Shape *Shape)
{
    GpPath *Path = NULL;

    CHECK(GdipCreatePath(FillModeAlternate, &Path));
    CHECK(GdipAddPathLine2(Path, Shape->Points, Shape->Count));
    if (Shape->Closed)
        CHECK(GdipClosePathFigure(Path));
    return Path;
}

/* An ellipse whose flattened outline ends where it starts */
static GpPath *
MakeEllipse(void)
{
    GpPath *Path = NULL, *Flat = NULL;
    INT Width, Height, Count;
    GpPointF Points[512];

    CHECK(GdipCreatePath(FillModeAlternate, &Path));
    for (Width = 30; Width < 60; Width++)
    {
        for (Height = 30; Height < 60; Height++)
        {
            GdipResetPath(Path);
            GdipAddPathEllipse(Path, 20.0f, 20.0f, (REAL)Width, (REAL)Height);
            GdipClonePath(Path, &Flat);
            GdipFlattenPath(Flat, NULL, 0.25f);
            GdipGetPointCount(Flat, &Count);
            if (Count > 1 && Count <= (INT)ARRAYSIZE(Points))
            {
                GdipGetPathPoints(Flat, Points, Count);
                if (Points[0].X == Points[Count - 1].X && Points[0].Y == Points[Count - 1].Y)
                {
                    GdipDeletePath(Flat);
                    return Path;
                }
            }
            GdipDeletePath(Flat);
        }
    }
    trace("no ellipse ends exactly where it starts\n");
    return Path;
}

/* Widens and draws one path: every point of the outline is a number near the shape, and
 * nothing is painted away from it. Returns a checksum of the picture. */
static DWORD
CheckWidened(GpGraphics *Graphics, GpBitmap *Bitmap, GpPen *Pen, GpPath *Path, const char *Name,
             const char *PenName, ARGB *Pixels)
{
    GpPath *Widened = NULL;
    INT i, Count = 0, Bad = 0, Stray = 0;
    DWORD Sum = 0;

    CHECK(GdipClonePath(Path, &Widened));
    CHECK(GdipWidenPath(Widened, Pen, NULL, 0.25f));
    CHECK(GdipGetPointCount(Widened, &Count));
    if (Count > 0)
    {
        GpPointF *Points = HeapAlloc(GetProcessHeap(), 0, Count * sizeof(*Points));

        CHECK(GdipGetPathPoints(Widened, Points, Count));
        for (i = 0; i < Count; i++)
        {
            /* also fails for a value that is not a number */
            if (!(Points[i].X > 0.0f && Points[i].X < SIDE && Points[i].Y > 0.0f && Points[i].Y < SIDE))
                Bad++;
        }
        HeapFree(GetProcessHeap(), 0, Points);
    }
    ok(!Bad, "%s, %s: %d of %d points are not by the shape\n", Name, PenName, Bad, Count);
    GdipDeletePath(Widened);

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    CHECK(GdipDrawPath(Graphics, Pen, Path));
    Read(Bitmap, Pixels);
    for (i = 0; i < SIDE * SIDE; i++)
    {
        if (Pixels[i] != 0xffffffff && (i % SIDE < 5 || i / SIDE < 5))
            Stray++;
        Sum = Sum * 31 + Pixels[i];
    }
    ok(!Stray, "%s, %s: %d pixels painted away from the shape\n", Name, PenName, Stray);
    return Sum;
}

static void
TestZeroLength(ARGB *Pixels)
{
    static const struct
    {
        const char *Name;
        INT Dash;           /* a predefined style, or 0 */
        INT Count;          /* lengths of a custom style */
        REAL Dashes[3];
        GpLineCap Cap;
    } Pens[] =
    {
        { "solid" },
        { "dash", DashStyleDash },
        { "dot", DashStyleDot },
        { "dash dot dot", DashStyleDashDotDot },
        { "two lengths", 0, 2, { 3.0f, 2.0f } },
        { "three lengths", 0, 3, { 3.0f, 1.0f, 2.0f } },
        { "one length", 0, 1, { 2.0f } },
        { "square caps", 0, 0, { 0 }, LineCapSquare },
        { "round caps", 0, 0, { 0 }, LineCapRound },
        { "triangle caps", 0, 0, { 0 }, LineCapTriangle },
        { "square anchors", 0, 0, { 0 }, LineCapSquareAnchor },
        { "arrow anchors, dashed", DashStyleDash, 0, { 0 }, LineCapArrowAnchor },
    };
    GpPath *Ellipse = MakeEllipse();
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = NULL;
    UINT i, j;

    CHECK(GdipCreateBitmapFromScan0(SIDE, SIDE, 0, PixelFormat32bppARGB, NULL, &Bitmap));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics));

    for (i = 0; i < ARRAYSIZE(Pens); i++)
    {
        GpPen *Pen = NULL;
        DWORD Sum, Previous = 0;

        CHECK(GdipCreatePen1(0xff000000, 6.0f, UnitPixel, &Pen));
        if (Pens[i].Dash)
            CHECK(GdipSetPenDashStyle(Pen, (GpDashStyle)Pens[i].Dash));
        if (Pens[i].Count)
            CHECK(GdipSetPenDashArray(Pen, Pens[i].Dashes, Pens[i].Count));
        if (Pens[i].Cap)
        {
            CHECK(GdipSetPenStartCap(Pen, Pens[i].Cap));
            CHECK(GdipSetPenEndCap(Pen, Pens[i].Cap));
        }

        for (j = 0; j < ARRAYSIZE(Shapes); j++)
        {
            GpPath *Path = MakeShape(&Shapes[j]);

            Sum = CheckWidened(Graphics, Bitmap, Pen, Path, Shapes[j].Name, Pens[i].Name, Pixels);
            trace("%s, %s: picture %08lx\n", Shapes[j].Name, Pens[i].Name, Sum);
            /* the pattern of a closed figure starts elsewhere when the start is repeated */
            if ((j & 1) && !(Shapes[j].Closed && (Pens[i].Dash || Pens[i].Count)))
                ok(Sum == Previous, "%s, %s: not drawn as without the segment of length zero\n",
                   Shapes[j - 1].Name, Pens[i].Name);
            Previous = Sum;
            GdipDeletePath(Path);
        }
        Sum = CheckWidened(Graphics, Bitmap, Pen, Ellipse, "ellipse", Pens[i].Name, Pixels);
        trace("ellipse, %s: picture %08lx\n", Pens[i].Name, Sum);
        GdipDeletePen(Pen);
    }

    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
    GdipDeletePath(Ellipse);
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

    /* first: the playback below does not get far without its fix */
    TestZeroLength(Direct);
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
