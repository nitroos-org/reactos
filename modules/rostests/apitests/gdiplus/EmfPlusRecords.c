/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for playing back the EMF+ records and objects that gdiplus records
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

#define CELL 50
#define COLUMNS 6
#define SIDE (CELL * COLUMNS)

#define CHECK(x) do { GpStatus s_ = (x); ok(s_ == Ok, "status %d\n", s_); } while (0)

static void
AddTriangle(GpPath *Path, REAL X, REAL Y)
{
    GpPointF Points[3] = { { X + 5, Y + 40 }, { X + 25, Y + 5 }, { X + 45, Y + 40 } };

    CHECK(GdipAddPathPolygon(Path, Points, 3));
}

/* Each step paints into a cell of its own; returns the number of cells */
static INT
Draw(GpGraphics *Graphics)
{
    GpSolidFill *Red = NULL;
    GpLineGradient *Preset = NULL, *Factors = NULL;
    GpPen *Pen = NULL, *CapPen = NULL;
    GpCustomLineCap *Cap = NULL;
    GpPath *Path = NULL, *CapPath = NULL, *Clip = NULL;
    GpRegion *Region = NULL;
    GpBitmap *Image = NULL;
    GpImageAttributes *Attributes = NULL;
    GpFontFamily *Family = NULL;
    GpFont *Font = NULL;
    GraphicsState State;
    GraphicsContainer Container;
    INT Cell = 0, i;
    ARGB Colors[3] = { 0xff0000ff, 0xff00ff00, 0xffff0000 };
    REAL Positions[3] = { 0.0f, 0.5f, 1.0f }, Blend[3] = { 0.0f, 1.0f, 0.25f };
    GpRectF Rects[3], Gradient = { 0, 0, CELL, CELL }, Src = { 0, 0, CELL, CELL };
    GpRect IntRects[3];
    REAL X, Y;

#define NEXT() (X = (REAL)(Cell % COLUMNS * CELL), Y = (REAL)(Cell / COLUMNS * CELL), Cell++)
#define RECTS() \
    for (i = 0; i < 3; i++) \
    { \
        Rects[i].X = X + 5 + i * 13; Rects[i].Y = Y + 5 + i * 13; Rects[i].Width = Rects[i].Height = 11; \
        IntRects[i].X = (INT)Rects[i].X; IntRects[i].Y = (INT)Rects[i].Y; \
        IntRects[i].Width = IntRects[i].Height = 11; \
    }

    CHECK(GdipCreateSolidFill(0xffff0000, &Red));
    CHECK(GdipCreatePen1(0xff000000, 3.0f, UnitPixel, &Pen));

    NEXT(); RECTS(); CHECK(GdipFillRectangles(Graphics, (GpBrush *)Red, Rects, 3));
    NEXT(); RECTS(); CHECK(GdipFillRectanglesI(Graphics, (GpBrush *)Red, IntRects, 3));
    NEXT(); RECTS(); Rects[0].X += 0.5f; CHECK(GdipDrawRectangles(Graphics, Pen, Rects, 3));
    NEXT(); RECTS(); CHECK(GdipDrawRectanglesI(Graphics, Pen, IntRects, 3));
    NEXT(); CHECK(GdipFillEllipse(Graphics, (GpBrush *)Red, X + 5, Y + 5, 40, 30));
    NEXT(); CHECK(GdipFillPie(Graphics, (GpBrush *)Red, X + 5, Y + 5, 40, 40, 0, 120));
    NEXT(); CHECK(GdipDrawArc(Graphics, Pen, X + 5, Y + 5, 40, 40, 0, 200));
    NEXT(); CHECK(GdipDrawEllipse(Graphics, Pen, X + 5, Y + 5, 40, 30));

    /* paths, with float and with integer points */
    CHECK(GdipCreatePath(FillModeAlternate, &Path));
    NEXT(); AddTriangle(Path, X + 0.5f, Y); CHECK(GdipFillPath(Graphics, (GpBrush *)Red, Path));
    CHECK(GdipResetPath(Path));
    NEXT(); AddTriangle(Path, X, Y); CHECK(GdipDrawPath(Graphics, Pen, Path));

    /* a dashed pen with custom caps */
    CHECK(GdipCreatePath(FillModeAlternate, &CapPath));
    CHECK(GdipAddPathLine(CapPath, -1.0f, -1.0f, 0.0f, 1.0f));
    CHECK(GdipAddPathLine(CapPath, 0.0f, 1.0f, 1.0f, -1.0f));
    CHECK(GdipCreateCustomLineCap(NULL, CapPath, LineCapFlat, 0.0f, &Cap));
    CHECK(GdipCreatePen1(0xff000000, 4.0f, UnitPixel, &CapPen));
    CHECK(GdipSetPenDashStyle(CapPen, DashStyleDash));
    CHECK(GdipSetPenCustomStartCap(CapPen, Cap));
    CHECK(GdipSetPenCustomEndCap(CapPen, Cap));
    NEXT(); CHECK(GdipDrawArc(Graphics, CapPen, X + 8, Y + 8, 34, 34, 0, 270));

    /* gradient brushes with preset colors and with blend factors */
    Gradient.X = 0; Gradient.Y = 0;
    CHECK(GdipCreateLineBrushFromRect(&Gradient, 0xff000000, 0xffff00ff, LinearGradientModeHorizontal,
                                      WrapModeTile, &Preset));
    CHECK(GdipSetLinePresetBlend(Preset, Colors, Positions, 3));
    NEXT(); CHECK(GdipFillRectangle(Graphics, (GpBrush *)Preset, X + 5, Y + 5, 40, 40));
    CHECK(GdipCreateLineBrushFromRect(&Gradient, 0xff000000, 0xffff00ff, LinearGradientModeHorizontal,
                                      WrapModeTile, &Factors));
    CHECK(GdipSetLineBlend(Factors, Blend, Positions, 3));
    NEXT(); CHECK(GdipFillRectangle(Graphics, (GpBrush *)Factors, X + 5, Y + 5, 40, 40));

    /* a region made of a rectangle and a path */
    NEXT();
    CHECK(GdipCreatePath(FillModeAlternate, &Clip));
    AddTriangle(Clip, X, Y);
    Rects[0].X = X + 5; Rects[0].Y = Y + 5; Rects[0].Width = 15; Rects[0].Height = 15;
    CHECK(GdipCreateRegionRect(&Rects[0], &Region));
    CHECK(GdipCombineRegionPath(Region, Clip, CombineModeUnion));
    CHECK(GdipFillRegion(Graphics, (GpBrush *)Red, Region));

    /* a region whose tree is a thousand levels deep */
    {
        GpRegion *Deep = NULL;
        GpRectF Stripe = { 0, 0, 2, 2 };

        NEXT();
        Stripe.X = X + 5; Stripe.Y = Y + 5;
        CHECK(GdipCreateRegionRect(&Stripe, &Deep));
        for (i = 1; i <= 1000; i++)
        {
            Stripe.X = X + 5 + (i % 20) * 2; Stripe.Y = Y + 5 + (i / 20 % 20) * 2;
            CHECK(GdipCombineRegionRect(Deep, &Stripe, CombineModeUnion));
        }
        CHECK(GdipFillRegion(Graphics, (GpBrush *)Red, Deep));
        GdipDeleteRegion(Deep);
    }

    /* clips and the three kinds of saved state */
    NEXT();
    CHECK(GdipSaveGraphics(Graphics, &State));
    CHECK(GdipResetPath(Path));
    AddTriangle(Path, X, Y);
    CHECK(GdipSetClipPath(Graphics, Path, CombineModeIntersect));
    CHECK(GdipBeginContainer2(Graphics, &Container));
    CHECK(GdipFillRectangle(Graphics, (GpBrush *)Red, 0, 0, SIDE, SIDE));
    CHECK(GdipEndContainer(Graphics, Container));
    CHECK(GdipRestoreGraphics(Graphics, State));

    NEXT();
    CHECK(GdipSaveGraphics(Graphics, &State));
    CHECK(GdipSetClipRegion(Graphics, Region, CombineModeReplace));
    CHECK(GdipTranslateWorldTransform(Graphics, X - (X - CELL), 0, MatrixOrderPrepend));
    CHECK(GdipRestoreGraphics(Graphics, State));
    Rects[1].X = Rects[1].Y = 0; Rects[1].Width = Rects[1].Height = CELL;
    Rects[2].X = X; Rects[2].Y = Y; Rects[2].Width = Rects[2].Height = CELL;
    CHECK(GdipBeginContainer(Graphics, &Rects[2], &Rects[1], UnitPixel, &Container));
    CHECK(GdipFillRectangle(Graphics, (GpBrush *)Red, 5, 5, 40, 40));
    CHECK(GdipEndContainer(Graphics, Container));

    /* an image */
    CHECK(GdipCreateBitmapFromScan0(8, 8, 0, PixelFormat32bppARGB, NULL, &Image));
    for (i = 0; i < 64; i++)
        CHECK(GdipBitmapSetPixel(Image, i % 8, i / 8, 0xff008000));
    CHECK(GdipCreateImageAttributes(&Attributes));
    NEXT();
    CHECK(GdipDrawImageRectRect(Graphics, (GpImage *)Image, X + 5, Y + 5, 40, 40, 0, 0, Src.Width / 8,
                                Src.Height / 8, UnitPixel, Attributes, NULL, NULL));
    GdipDisposeImageAttributes(Attributes);

    /* text as glyphs: an odd and an even number of them */
    CHECK(GdipCreateFontFamilyFromName(L"Tahoma", NULL, &Family));
    CHECK(GdipCreateFont(Family, 20.0f, FontStyleRegular, UnitPixel, &Font));
    for (i = 3; i <= 4; i++)
    {
        PointF Where[4];
        INT j;

        NEXT();
        for (j = 0; j < i; j++)
        {
            Where[j].X = X + 3 + j * 11;
            Where[j].Y = Y + 30;
        }
        CHECK(GdipDrawDriverString(Graphics, L"MMMM", i, Font, (GpBrush *)Red, Where,
                                   DriverStringOptionsCmapLookup, NULL));
    }

    GdipDeleteFont(Font);
    GdipDeleteFontFamily(Family);
    GdipDisposeImage((GpImage *)Image);
    GdipDeleteRegion(Region);
    GdipDeletePath(Clip);
    GdipDeletePath(Path);
    GdipDeletePath(CapPath);
    GdipDeleteCustomLineCap(Cap);
    GdipDeleteBrush((GpBrush *)Factors);
    GdipDeleteBrush((GpBrush *)Preset);
    GdipDeletePen(CapPen);
    GdipDeletePen(Pen);
    GdipDeleteBrush((GpBrush *)Red);
    return Cell;
#undef RECTS
#undef NEXT
}

/* gdiplus records closed curves as paths, so records of this type are made here: a color, a
   tension, a count of three and the points as floats, as integers or as relative integers */
static void
PlayClosedCurves(const GpMetafile *Metafile)
{
    struct
    {
        DWORD Color;
        float Tension;
        DWORD Count;
        union
        {
            float F[6];
            INT16 C[6];
            signed char P[8];
        } Points;
    } Data = { 0xff0000ff, 0.5f, 3 };
    static const float Float[6] = { 5, 5, 40, 10, 20, 40 };
    static const INT16 Compact[6] = { 5, 5, 40, 10, 20, 40 };
    static const signed char Relative[8] = { 5, 5, 35, 5, -20, 30 };
    const UINT Fixed = 3 * sizeof(DWORD);
    GpStatus Status;

    memcpy(Data.Points.F, Float, sizeof(Float));
    Status = GdipPlayMetafileRecord(Metafile, 0x4016 /* FillClosedCurve */, 0x8000,
                                    Fixed + sizeof(Float), (const BYTE *)&Data);
    ok(Status == Ok, "float points: status %d\n", Status);
    memcpy(Data.Points.C, Compact, sizeof(Compact));
    Status = GdipPlayMetafileRecord(Metafile, 0x4016, 0x8000 | 0x4000, Fixed + sizeof(Compact),
                                    (const BYTE *)&Data);
    ok(Status == Ok, "integer points: status %d\n", Status);
    memcpy(Data.Points.P, Relative, sizeof(Relative));
    Status = GdipPlayMetafileRecord(Metafile, 0x4016, 0x8000 | 0x0800, Fixed + sizeof(Relative),
                                    (const BYTE *)&Data);
    ok(Status == Ok, "relative points: status %d\n", Status);
}

struct PlayContext
{
    const GpMetafile *Metafile;
    UINT Records, Refused;
};

static BOOL CALLBACK
PlayRecord(EmfPlusRecordType Type, UINT Flags, UINT Size, const BYTE *Data, VOID *Parameter)
{
    struct PlayContext *Context = Parameter;
    GpStatus Status = GdipPlayMetafileRecord(Context->Metafile, Type, Flags, Size, Data);

    if (!Context->Records++)
        PlayClosedCurves(Context->Metafile);
    if (Status != Ok && Status != NotImplemented)
    {
        trace("record type 0x%x flags 0x%x size %u: status %d\n", Type, Flags, Size, Status);
        Context->Refused++;
    }
    return TRUE;
}

static void
CheckCells(GpBitmap *Bitmap, INT Cells, const char *How)
{
    INT Cell, x, y, Painted;
    ARGB Color;

    for (Cell = 0; Cell < Cells; Cell++)
    {
        Painted = 0;
        for (y = 0; y < CELL; y++)
        {
            for (x = 0; x < CELL; x++)
            {
                Color = 0;
                GdipBitmapGetPixel(Bitmap, Cell % COLUMNS * CELL + x, Cell / COLUMNS * CELL + y, &Color);
                if (Color != 0xffffffff)
                    Painted++;
            }
        }
        ok(Painted > 20, "%s: cell %d has %d painted pixels\n", How, Cell, Painted);
    }
}

START_TEST(EmfPlusRecords)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    GpRectF Frame = { 0.0f, 0.0f, SIDE, SIDE };
    GpMetafile *Metafile = NULL;
    GpGraphics *Graphics = NULL;
    GpBitmap *Bitmap = NULL;
    GpPointF Origin = { 0.0f, 0.0f };
    struct PlayContext Context = { NULL, 0, 0 };
    HDC hdc;
    INT Cells;

    CHECK(GdiplusStartup(&Token, &Input, NULL));
    hdc = CreateCompatibleDC(NULL);

    CHECK(GdipRecordMetafile(hdc, EmfTypeEmfPlusOnly, &Frame, MetafileFrameUnitPixel, L"records", &Metafile));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Metafile, &Graphics));
    Cells = Draw(Graphics);
    CHECK(GdipDeleteGraphics(Graphics));

    CHECK(GdipCreateBitmapFromScan0(SIDE, SIDE, 0, PixelFormat32bppARGB, NULL, &Bitmap));
    CHECK(GdipGetImageGraphicsContext((GpImage *)Bitmap, &Graphics));

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    CHECK(GdipDrawImageRect(Graphics, (GpImage *)Metafile, 0, 0, SIDE, SIDE));
    CheckCells(Bitmap, Cells, "DrawImage");

    CHECK(GdipGraphicsClear(Graphics, 0xffffffff));
    Context.Metafile = Metafile;
    CHECK(GdipEnumerateMetafileDestPoint(Graphics, Metafile, &Origin, PlayRecord, &Context, NULL));
    ok(Context.Records > 30, "%u records\n", Context.Records);
    ok(!Context.Refused, "%u records refused\n", Context.Refused);
    CheckCells(Bitmap, Cells, "enumerate");

    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
    GdipDisposeImage((GpImage *)Metafile);
    DeleteDC(hdc);
    GdiplusShutdown(Token);
}
