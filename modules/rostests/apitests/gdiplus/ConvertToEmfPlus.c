/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     GdipConvertToEmfPlus makes EMF+ records from GDI records
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The GDI records of a metafile are never smoothed. The converted metafile has the smoothing mode of the reference graphics
 * in a record of its own, so it is smoothed wherever it is drawn. The amounts of ink are those of Windows 10 (build 19045).
 * It draws any metafile one pixel narrower and lower than the rectangle, that is up to 14 percent less ink at this size.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>
#include <math.h>

#define W 26
#define H 18

#define PLUS_SET_SMOOTHING 0x401e

typedef enum
{
    PolygonFill, PolygonPen, PolygonHollow, StarAlternate, StarWinding, TwoPolygons, Lines, LinesTo, SeveralLines, Curves, LineSegments,
    RectanglePen, RectangleFill, EllipsePen, RoundRectangle, ArcOnly, PieShape, ChordShape, AngleArcLine, WidePen, InsideFrame,
    PathFill, PathStroke, PathBoth, Anisotropic, Isotropic, WorldTransform, SaveAndRestore, ClippedRectangle, StockObjects,
    RasterXor, RasterNop, RasterWhite, Text, ExtPenRound, ExtPenFlat, ExtPenSquare, ExtPenDot,
    /* What Windows does with these is not known, they are refused */
    PenDot, PenDashDot, PenDashDotDot, ExtPenDashDot, ExtPenDashDotDot, WhitePen, RightMultiply, IdentityTransform, NestedSave,
    RasterBlack, RasterNot, RasterMask, RasterMerge, TwoPoints, AbortedPath, NoClip,
    WhiteBrush, BlackBrush, PaletteRgbBrush
} KIND;

static const struct
{
    const char *name;
    KIND kind;
    GpStatus status;
    int reason;
    int ink;            /* the coverage of all pixels, 255 for a full one */
    BOOL filled;        /* the outline is that of a fill, not that of a thin pen, and must be smoothed */
} g_tests[] =
{
    { "Polygon", PolygonFill, Ok, 0, 21237, TRUE },
    { "Polygon with a pen", PolygonPen, Ok, 0, 26753 },
    { "Polygon without a brush", PolygonHollow, Ok, 0, 10470 },
    { "Star, alternate", StarAlternate, Ok, 0, 9867, TRUE },
    { "Star, winding", StarWinding, Ok, 0, 14281, TRUE },
    { "PolyPolygon", TwoPolygons, Ok, 0, 40211 },
    { "Polyline", Lines, Ok, 0, 8007 },
    { "PolylineTo", LinesTo, Ok, 0, 11210 },
    { "PolyPolyline", SeveralLines, Ok, 0, 11560 },
    { "PolyBezier", Curves, Ok, 0, 5458 },
    { "LineTo", LineSegments, Ok, 0, 8011 },
    { "Rectangle with a pen", RectanglePen, Ok, 0, 48343 },
    { "Rectangle", RectangleFill, Ok, 0, 41040, TRUE },
    { "Ellipse", EllipsePen, Ok, 0, 40018 },
    { "RoundRect", RoundRectangle, Ok, 0, 49712 },
    { "Arc", ArcOnly, Ok, 0, 5772 },
    { "Pie", PieShape, Ok, 0, 24224 },
    { "Chord", ChordShape, Ok, 0, 26406 },
    { "AngleArc", AngleArcLine, Ok, 0, 7189 },
    { "Wide pen", WidePen, Ok, 0, 8007 },
    { "PS_INSIDEFRAME", InsideFrame, Ok, 0, 48343 },
    { "ExtCreatePen, round", ExtPenRound, Ok, 0, 8007 },
    { "ExtCreatePen, flat and bevel", ExtPenFlat, Ok, 0, 8007 },
    { "ExtCreatePen, square and miter", ExtPenSquare, Ok, 0, 8007 },
    { "ExtCreatePen, PS_COSMETIC and PS_DOT", ExtPenDot, Ok, 0, 2302 },
    { "FillPath", PathFill, Ok, 0, 21680, TRUE },
    { "StrokePath", PathStroke, Ok, 0, 10305 },
    { "StrokeAndFillPath", PathBoth, Ok, 0, 27262 },
    { "MM_ANISOTROPIC", Anisotropic, Ok, 0, 11688 },
    { "MM_ISOTROPIC", Isotropic, Ok, 0, 7930, TRUE },
    { "SetWorldTransform", WorldTransform, Ok, 0, 6657, TRUE },
    { "SaveDC and RestoreDC", SaveAndRestore, Ok, 0, 20194, TRUE },
    { "IntersectClipRect", ClippedRectangle, Ok, 0, 10263, TRUE },
    { "Stock objects", StockObjects, Ok, 0, 51089 },
    { "R2_XORPEN", RasterXor, Aborted, 1, 0 },
    { "R2_NOP", RasterNop, Aborted, 1, 0 },
    { "R2_WHITE", RasterWhite, Aborted, 1, 0 },
    { "ExtTextOut", Text, Aborted, 2, 0 },
    { "CreatePen, PS_DOT", PenDot, NotImplemented, 0, 0 },
    { "CreatePen, PS_DASHDOT", PenDashDot, NotImplemented, 0, 0 },
    { "CreatePen, PS_DASHDOTDOT", PenDashDotDot, NotImplemented, 0, 0 },
    { "ExtCreatePen, PS_DASHDOT", ExtPenDashDot, NotImplemented, 0, 0 },
    { "ExtCreatePen, PS_DASHDOTDOT", ExtPenDashDotDot, NotImplemented, 0, 0 },
    { "WHITE_PEN", WhitePen, NotImplemented, 0, 0 },
    { "MWT_RIGHTMULTIPLY", RightMultiply, NotImplemented, 0, 0 },
    { "MWT_IDENTITY", IdentityTransform, NotImplemented, 0, 0 },
    { "Two levels of SaveDC", NestedSave, NotImplemented, 0, 0 },
    { "R2_BLACK", RasterBlack, NotImplemented, 0, 0 },
    { "R2_NOT", RasterNot, NotImplemented, 0, 0 },
    { "R2_MASKPEN", RasterMask, NotImplemented, 0, 0 },
    { "R2_MERGEPEN", RasterMerge, NotImplemented, 0, 0 },
    { "Polygon of two points", TwoPoints, NotImplemented, 0, 0 },
    { "AbortPath", AbortedPath, NotImplemented, 0, 0 },
    { "Drawn after the clip region was taken away", NoClip, NotImplemented, 0, 0 },
    { "WHITE_BRUSH", WhiteBrush, NotImplemented, 0, 0 },
    { "BLACK_BRUSH", BlackBrush, NotImplemented, 0, 0 },
    { "PALETTERGB", PaletteRgbBrush, NotImplemented, 0, 0 },
};

static void DrawRecords(HDC hdc, KIND kind)
{
    static const POINT triangle[3] = { { 20, 10 }, { 700, 210 }, { 130, 440 } };
    static const POINT star[5] = { { 350, 10 }, { 560, 440 }, { 40, 170 }, { 660, 170 }, { 140, 440 } };
    static const POINT two[7] = { { 20, 10 }, { 400, 10 }, { 200, 400 }, { 300, 60 }, { 700, 60 }, { 700, 420 }, { 300, 420 } };
    static const POINT curve[7] = { { 20, 220 }, { 120, 0 }, { 260, 0 }, { 360, 220 }, { 460, 440 }, { 600, 440 }, { 700, 220 } };
    static const INT counts[2] = { 3, 4 };
    static const DWORD line_counts[2] = { 3, 4 };
    XFORM xform = { 0.5f, 0.25f, -0.25f, 0.5f, 200, 30 };
    HBRUSH brush = CreateSolidBrush(RGB(0xE0, 0x40, 0x20)), brush2 = CreateSolidBrush(RGB(0x20, 0xA0, 0x30));
    HPEN pen = CreatePen(PS_SOLID, 0, RGB(0x10, 0x60, 0xE0)), wide = CreatePen(kind == InsideFrame ? PS_INSIDEFRAME : PS_SOLID, 40, RGB(1, 2, 3));

    LOGBRUSH solid = { BS_SOLID, RGB(1, 2, 3), 0 };
    HPEN dashed;

    if (kind == ExtPenDashDot || kind == ExtPenDashDotDot)
        dashed = ExtCreatePen(PS_GEOMETRIC | (kind == ExtPenDashDot ? PS_DASHDOT : PS_DASHDOTDOT), 40, &solid, 0, NULL);
    else if (kind == ExtPenRound)
        dashed = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, 40, &solid, 0, NULL);
    else if (kind == ExtPenFlat)
        dashed = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT | PS_JOIN_BEVEL, 40, &solid, 0, NULL);
    else if (kind == ExtPenSquare)
        dashed = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_SQUARE | PS_JOIN_MITER, 40, &solid, 0, NULL);
    else if (kind == ExtPenDot)
        dashed = ExtCreatePen(PS_COSMETIC | PS_DOT, 1, &solid, 0, NULL);
    else
        dashed = CreatePen(kind == PenDot ? PS_DOT : kind == PenDashDot ? PS_DASHDOT : PS_DASHDOTDOT, 1, RGB(1, 2, 3));

    SelectObject(hdc, brush);
    SelectObject(hdc, GetStockObject(NULL_PEN));
    switch (kind)
    {
    case PolygonFill:   Polygon(hdc, triangle, 3); break;
    case PolygonPen:    SelectObject(hdc, pen); Polygon(hdc, triangle, 3); break;
    case PolygonHollow: SelectObject(hdc, pen); SelectObject(hdc, GetStockObject(NULL_BRUSH)); Polygon(hdc, triangle, 3); break;
    case StarAlternate: SetPolyFillMode(hdc, ALTERNATE); Polygon(hdc, star, 5); break;
    case StarWinding:   SetPolyFillMode(hdc, WINDING); Polygon(hdc, star, 5); break;
    case TwoPolygons:   SelectObject(hdc, pen); PolyPolygon(hdc, two, counts, 2); break;
    case Lines:         SelectObject(hdc, pen); Polyline(hdc, triangle, 3); break;
    case LinesTo:       SelectObject(hdc, pen); MoveToEx(hdc, 600, 400, NULL); PolylineTo(hdc, triangle, 3); break;
    case SeveralLines:  SelectObject(hdc, pen); PolyPolyline(hdc, two, line_counts, 2); break;
    case Curves:        SelectObject(hdc, pen); PolyBezier(hdc, curve, 7); break;
    case LineSegments:  SelectObject(hdc, pen); MoveToEx(hdc, 20, 10, NULL); LineTo(hdc, 700, 210); LineTo(hdc, 130, 440); break;
    case RectanglePen:  SelectObject(hdc, pen); Rectangle(hdc, 30, 30, 690, 430); break;
    case RectangleFill: Rectangle(hdc, 30, 30, 690, 430); break;
    case EllipsePen:    SelectObject(hdc, pen); Ellipse(hdc, 20, 10, 700, 440); break;
    case RoundRectangle: SelectObject(hdc, pen); RoundRect(hdc, 20, 10, 700, 440, 200, 150); break;
    case ArcOnly:       SelectObject(hdc, pen); Arc(hdc, 20, 10, 700, 440, 700, 100, 100, 440); break;
    case PieShape:      SelectObject(hdc, pen); Pie(hdc, 20, 10, 700, 440, 700, 100, 100, 440); break;
    case ChordShape:    SelectObject(hdc, pen); Chord(hdc, 20, 10, 700, 440, 700, 100, 100, 440); break;
    case AngleArcLine:  SelectObject(hdc, pen); MoveToEx(hdc, 20, 20, NULL); AngleArc(hdc, 350, 220, 200, 30, 220); break;
    case WidePen:       SelectObject(hdc, wide); Polyline(hdc, triangle, 3); break;
    case InsideFrame:   SelectObject(hdc, wide); Rectangle(hdc, 30, 30, 690, 430); break;
    case PathFill:
    case PathStroke:
    case PathBoth:
        SelectObject(hdc, pen);
        BeginPath(hdc);
        MoveToEx(hdc, 20, 220, NULL);
        PolyBezierTo(hdc, curve + 1, 3);
        LineTo(hdc, 700, 400);
        LineTo(hdc, 30, 430);
        CloseFigure(hdc);
        EndPath(hdc);
        if (kind == PathFill)
            FillPath(hdc);
        else if (kind == PathStroke)
            StrokePath(hdc);
        else
            StrokeAndFillPath(hdc);
        break;
    case Anisotropic:
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowOrgEx(hdc, -100, -50, NULL);
        SetWindowExtEx(hdc, 1000, 1000, NULL);
        SetViewportExtEx(hdc, 760, 490, NULL);
        SelectObject(hdc, pen);
        Polygon(hdc, triangle, 3);
        break;
    case Isotropic:
        SetMapMode(hdc, MM_ISOTROPIC);
        SetWindowExtEx(hdc, 1000, 1000, NULL);
        SetViewportExtEx(hdc, 760, 490, NULL);
        SetViewportOrgEx(hdc, 30, 20, NULL);
        Polygon(hdc, triangle, 3);
        break;
    case WorldTransform:
        SetGraphicsMode(hdc, GM_ADVANCED);
        SetWorldTransform(hdc, &xform);
        Polygon(hdc, triangle, 3);
        break;
    case SaveAndRestore:
        SaveDC(hdc);
        SelectObject(hdc, brush2);
        Rectangle(hdc, 20, 10, 300, 200);
        RestoreDC(hdc, -1);
        Rectangle(hdc, 350, 220, 700, 440);
        break;
    case ClippedRectangle: IntersectClipRect(hdc, 100, 60, 400, 300); Polygon(hdc, triangle, 3); break;
    case StockObjects:
        SelectObject(hdc, GetStockObject(GRAY_BRUSH));
        SelectObject(hdc, GetStockObject(BLACK_PEN));
        Rectangle(hdc, 20, 10, 700, 440);
        break;
    case RasterXor:     SetROP2(hdc, R2_XORPEN); Polygon(hdc, triangle, 3); break;
    case RasterNop:     SetROP2(hdc, R2_NOP); Polygon(hdc, triangle, 3); break;
    case RasterWhite:   SetROP2(hdc, R2_WHITE); Polygon(hdc, triangle, 3); break;
    case RasterBlack:   SetROP2(hdc, R2_BLACK); Polygon(hdc, triangle, 3); break;
    case RasterNot:     SetROP2(hdc, R2_NOT); Polygon(hdc, triangle, 3); break;
    case RasterMask:    SetROP2(hdc, R2_MASKPEN); Polygon(hdc, triangle, 3); break;
    case RasterMerge:   SetROP2(hdc, R2_MERGEPEN); Polygon(hdc, triangle, 3); break;
    case Text:          ExtTextOutA(hdc, 60, 300, 0, NULL, "Ab", 2, NULL); break;
    case ExtPenRound:
    case ExtPenFlat:
    case ExtPenSquare:
    case ExtPenDot:
    case PenDot:
    case PenDashDot:
    case PenDashDotDot:
    case ExtPenDashDot:
    case ExtPenDashDotDot:
        SelectObject(hdc, dashed);
        Polyline(hdc, triangle, 3);
        break;
    case TwoPoints:     SelectObject(hdc, pen); Polygon(hdc, triangle, 2); break;
    case AbortedPath:
        BeginPath(hdc);
        Polyline(hdc, triangle, 3);
        AbortPath(hdc);
        Polygon(hdc, triangle, 3);
        break;
    case NoClip:
        IntersectClipRect(hdc, 100, 60, 400, 300);
        Polygon(hdc, triangle, 3);
        ExtSelectClipRgn(hdc, NULL, RGN_COPY);
        Polygon(hdc, triangle, 3);
        break;
    case WhiteBrush:    SelectObject(hdc, GetStockObject(WHITE_BRUSH)); Polygon(hdc, triangle, 3); break;
    case BlackBrush:    SelectObject(hdc, GetStockObject(BLACK_BRUSH)); Polygon(hdc, triangle, 3); break;
    case PaletteRgbBrush:
        DeleteObject(brush2);
        brush2 = CreateSolidBrush(PALETTERGB(0x20, 0xA0, 0x30));
        SelectObject(hdc, brush2);
        Polygon(hdc, triangle, 3);
        break;
    case WhitePen:      SelectObject(hdc, GetStockObject(WHITE_PEN)); Polyline(hdc, triangle, 3); break;
    case RightMultiply:
    case IdentityTransform:
        SetGraphicsMode(hdc, GM_ADVANCED);
        SetWorldTransform(hdc, &xform);
        ModifyWorldTransform(hdc, &xform, kind == RightMultiply ? MWT_RIGHTMULTIPLY : MWT_IDENTITY);
        Polygon(hdc, triangle, 3);
        break;
    case NestedSave:
        SaveDC(hdc);
        SelectObject(hdc, brush2);
        SaveDC(hdc);
        Rectangle(hdc, 20, 10, 300, 200);
        RestoreDC(hdc, -1);
        RestoreDC(hdc, -1);
        Rectangle(hdc, 350, 220, 700, 440);
        break;
    }
    SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    SelectObject(hdc, GetStockObject(NULL_PEN));
    DeleteObject(brush);
    DeleteObject(brush2);
    DeleteObject(pen);
    DeleteObject(wide);
    DeleteObject(dashed);
}

/* A metafile of about 756 x 492 pixels, whatever the size of the screen is */
static GpMetafile *CreateSource(KIND kind)
{
    HDC screen = GetDC(NULL), hdc;
    RECT frame = { 0, 0, 0, 0 };
    GpMetafile *metafile = NULL;

    frame.right = MulDiv(75616, GetDeviceCaps(screen, HORZSIZE), GetDeviceCaps(screen, HORZRES));
    frame.bottom = MulDiv(49157, GetDeviceCaps(screen, VERTSIZE), GetDeviceCaps(screen, VERTRES));
    ReleaseDC(NULL, screen);
    hdc = CreateEnhMetaFileW(NULL, NULL, &frame, NULL);
    ok(hdc != NULL, "No metafile DC\n");
    DrawRecords(hdc, kind);
    ok_int(GdipCreateMetafileFromEmf(CloseEnhMetaFile(hdc), TRUE, &metafile), Ok);
    return metafile;
}

static GpGraphics *CreateGraphics(DWORD *Pixels, SmoothingMode Smoothing, GpBitmap **Bitmap)
{
    GpGraphics *Graphics = NULL;

    memset(Pixels, 0, W * H * sizeof(DWORD));
    ok_int(GdipCreateBitmapFromScan0(W, H, W * 4, PixelFormat32bppARGB, (BYTE *)Pixels, Bitmap), Ok);
    ok_int(GdipGetImageGraphicsContext((GpImage *)*Bitmap, &Graphics), Ok);
    ok_int(GdipSetSmoothingMode(Graphics, Smoothing), Ok);
    ok_int(GdipSetPixelOffsetMode(Graphics, PixelOffsetModeHalf), Ok);
    return Graphics;
}

/* The ink of the metafile on a graphics, *Partial is the number of pixels that are painted in part */
static int DrawMetafile(GpMetafile *Metafile, SmoothingMode Smoothing, int *Partial)
{
    static DWORD Pixels[W * H];
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = CreateGraphics(Pixels, Smoothing, &Bitmap);
    int i, Ink = 0;

    ok_int(GdipDrawImageRect(Graphics, (GpImage *)Metafile, 2, 1, 20, 13), Ok);
    GdipFlush(Graphics, FlushIntentionSync);
    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);

    *Partial = 0;
    for (i = 0; i < W * H; i++)
    {
        int Alpha = Pixels[i] >> 24;

        Ink += Alpha;
        *Partial += Alpha != 0 && Alpha != 255;
    }
    return Ink;
}

typedef struct
{
    int smoothing, plain;
} MODES;

static BOOL CALLBACK EnumProc(EmfPlusRecordType Type, UINT Flags, UINT Size, const BYTE *Data, void *Context)
{
    MODES *Modes = Context;

    if ((int)Type == PLUS_SET_SMOOTHING)
        Modes->smoothing = Flags;
    else if (Type >= EMR_POLYBEZIER && Type <= EMR_GRADIENTFILL && Type != EMR_EOF && Type != EMR_GDICOMMENT)
        Modes->plain++;
    return TRUE;
}

static GpStatus Convert(GpMetafile *Source, SmoothingMode Smoothing, EmfType Type, BOOL *Reason, GpMetafile **Result)
{
    static DWORD Pixels[W * H];
    GpBitmap *Bitmap = NULL;
    GpGraphics *Graphics = CreateGraphics(Pixels, Smoothing, &Bitmap);
    GpStatus Status = GdipConvertToEmfPlus(Graphics, Source, Reason, Type, L"test", Result);

    GdipDeleteGraphics(Graphics);
    GdipDisposeImage((GpImage *)Bitmap);
    return Status;
}

static void TestKind(int Index)
{
    const char *Name = g_tests[Index].name;
    GpMetafile *Source = CreateSource(g_tests[Index].kind), *Result = NULL;
    MetafileHeader Header;
    BOOL Reason = 7;
    GpStatus Status;
    int Ink, Partial;

    if (!Source)
        return;

    Status = Convert(Source, SmoothingModeAntiAlias, EmfTypeEmfPlusOnly, &Reason, &Result);
    ok(Status == g_tests[Index].status, "%s: status %d\n", Name, Status);
    ok(Reason == g_tests[Index].reason, "%s: reason %d\n", Name, Reason);
    ok((Result != NULL) == (g_tests[Index].status == Ok), "%s: result %p\n", Name, Result);

    if (Result)
    {
        ok_int(GdipGetMetafileHeaderFromMetafile(Result, &Header), Ok);
        ok(Header.Type == MetafileTypeEmfPlusOnly, "%s: type %d\n", Name, Header.Type);

        Ink = DrawMetafile(Source, SmoothingModeAntiAlias, &Partial);
        ok(Partial == 0, "%s: the GDI records are smoothed, %d pixels\n", Name, Partial);
        Ink = DrawMetafile(Result, SmoothingModeNone, &Partial);
        if (g_tests[Index].filled)
            ok(Partial > 0, "%s: the converted records are not smoothed\n", Name);
        else
            trace("%s: %d pixels are painted in part\n", Name, Partial);
        /* FIXME: A pen of one pixel with dots is played without smoothing */
        todo_if(g_tests[Index].kind == ExtPenDot)
        ok(Ink >= g_tests[Index].ink * 0.9 && Ink <= g_tests[Index].ink * 1.2, "%s: ink %d, expected %d\n", Name, Ink, g_tests[Index].ink);
        GdipDisposeImage((GpImage *)Result);
    }
    GdipDisposeImage((GpImage *)Source);
}

/* The smoothing comes from the reference graphics */
static void TestModes(void)
{
    static const struct { SmoothingMode mode; int flags; } Smoothing[] = { { SmoothingModeNone, 6 }, { SmoothingModeAntiAlias, 9 } };
    static DWORD Pixels[W * H];
    int i, Partial;

    for (i = 0; i < _countof(Smoothing); i++)
    {
        GpMetafile *Source = CreateSource(PolygonFill), *Result = NULL;
        GpRectF Rect = { 2, 1, 20, 13 };
        MODES Modes = { -1, 0 };
        GpBitmap *Bitmap = NULL;
        GpGraphics *Graphics;

        ok_int(Convert(Source, Smoothing[i].mode, EmfTypeEmfPlusOnly, NULL, &Result), Ok);
        if (Result)
        {
            Graphics = CreateGraphics(Pixels, SmoothingModeNone, &Bitmap);
            ok_int(GdipEnumerateMetafileDestRect(Graphics, Result, &Rect, EnumProc, &Modes, NULL), Ok);
            GdipDeleteGraphics(Graphics);
            GdipDisposeImage((GpImage *)Bitmap);
            ok_int(Modes.smoothing, Smoothing[i].flags);
            ok_int(Modes.plain, 0);

            DrawMetafile(Result, SmoothingModeAntiAlias, &Partial);
            ok((Partial > 0) == (Smoothing[i].mode == SmoothingModeAntiAlias), "Mode %d: %d pixels in part\n", Smoothing[i].mode, Partial);
            GdipDisposeImage((GpImage *)Result);
        }
        GdipDisposeImage((GpImage *)Source);
    }
}

static void TestArguments(void)
{
    GpMetafile *Source = CreateSource(PolygonFill), *Result = NULL, *Again;
    BOOL Reason = 7;

    ok_int(Convert(Source, SmoothingModeAntiAlias, EmfTypeEmfOnly, &Reason, &Result), InvalidParameter);
    ok_int(Reason, 7);
    ok(Result == NULL, "Result %p\n", Result);

    ok_int(Convert(Source, SmoothingModeAntiAlias, EmfTypeEmfPlusOnly, NULL, &Result), Ok);
    if (Result)
    {
        Again = NULL;
        Reason = 7;
        ok_int(Convert(Result, SmoothingModeAntiAlias, EmfTypeEmfPlusOnly, &Reason, &Again), InvalidParameter);
        ok_int(Reason, 0);
        ok(Again == NULL, "Result %p\n", Again);
        GdipDisposeImage((GpImage *)Result);
    }
    GdipDisposeImage((GpImage *)Source);
}

/* A Windows metafile becomes GDI records when it is loaded, they are converted as well */
static void TestWindowsMetafile(void)
{
    static const POINT triangle[3] = { { 20, 10 }, { 700, 210 }, { 130, 440 } };
    WmfPlaceableFileHeader Header = { 0x9AC6CDD7, 0, { 0, 0, 760, 490 }, 96 };
    GpMetafile *Source = NULL, *Result = NULL;
    HBRUSH hBrush = CreateSolidBrush(RGB(0xE0, 0x40, 0x20));
    HDC hdc = CreateMetaFileW(NULL);
    BOOL Reason = 7;
    int i, Partial;

    for (i = 0; i < FIELD_OFFSET(WmfPlaceableFileHeader, Checksum) / sizeof(INT16); i++)
        Header.Checksum ^= ((INT16 *)&Header)[i];

    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowOrgEx(hdc, 0, 0, NULL);
    SetWindowExtEx(hdc, 760, 490, NULL);
    SelectObject(hdc, hBrush);
    SelectObject(hdc, GetStockObject(NULL_PEN));
    Polygon(hdc, triangle, 3);
    SelectObject(hdc, GetStockObject(BLACK_BRUSH));
    DeleteObject(hBrush);

    ok_int(GdipCreateMetafileFromWmf(CloseMetaFile(hdc), TRUE, &Header, &Source), Ok);
    if (!Source)
        return;

    ok_int(Convert(Source, SmoothingModeAntiAlias, EmfTypeEmfPlusOnly, &Reason, &Result), Ok);
    ok_int(Reason, 0);
    ok(Result != NULL, "No result\n");
    if (Result)
    {
        DrawMetafile(Result, SmoothingModeNone, &Partial);
        ok(Partial > 0, "The converted records are not smoothed\n");
        GdipDisposeImage((GpImage *)Result);
    }
    GdipDisposeImage((GpImage *)Source);
}

/* Nothing of a metafile with a damaged record is converted */
static void TestDamaged(void)
{
    static const struct { const char *name; DWORD type; UINT field; DWORD value; } Tests[] =
    {
        { "Undamaged", 0 },
        { "Too many points", EMR_POLYGON16, FIELD_OFFSET(EMRPOLYGON16, cpts), 0x10000000 },
        { "A record longer than the metafile", EMR_POLYGON16, FIELD_OFFSET(EMR, nSize), 0x100000 },
        { "A record without its handle", EMR_SELECTOBJECT, FIELD_OFFSET(EMRSELECTOBJECT, ihObject), 1000 },
        { "A brush out of the table", EMR_CREATEBRUSHINDIRECT, FIELD_OFFSET(EMRCREATEBRUSHINDIRECT, ihBrush), 1000 },
    };
    int i;

    for (i = 0; i < _countof(Tests); i++)
    {
        GpMetafile *Source = CreateSource(PolygonFill), *Damaged = NULL, *Result = NULL;
        HENHMETAFILE hemf = NULL;
        BOOL Reason = 7, Found = FALSE;
        UINT Size, Offset;
        BYTE *Bits;
        GpStatus Status;

        ok_int(GdipGetHemfFromMetafile(Source, &hemf), Ok);
        GdipDisposeImage((GpImage *)Source);
        Size = GetEnhMetaFileBits(hemf, 0, NULL);
        Bits = HeapAlloc(GetProcessHeap(), 0, Size);
        ok(Bits != NULL && GetEnhMetaFileBits(hemf, Size, Bits) == Size, "%s: no bits\n", Tests[i].name);
        DeleteEnhMetaFile(hemf);
        if (!Bits)
            continue;

        for (Offset = 0; Tests[i].type && !Found && Offset < Size; Offset += ((ENHMETARECORD *)(Bits + Offset))->nSize)
        {
            if (((ENHMETARECORD *)(Bits + Offset))->iType == Tests[i].type)
            {
                *(DWORD *)(Bits + Offset + Tests[i].field) = Tests[i].value;
                Found = TRUE;
                break;
            }
        }
        ok(Found == (Tests[i].type != 0), "%s: no such record\n", Tests[i].name);

        hemf = SetEnhMetaFileBits(Size, Bits);
        HeapFree(GetProcessHeap(), 0, Bits);
        if (!hemf || GdipCreateMetafileFromEmf(hemf, TRUE, &Damaged) != Ok)
        {
            skip("%s: no metafile\n", Tests[i].name);
            if (hemf)
                DeleteEnhMetaFile(hemf);
            continue;
        }

        Status = Convert(Damaged, SmoothingModeAntiAlias, EmfTypeEmfPlusOnly, &Reason, &Result);
        ok(Status == (Tests[i].type ? NotImplemented : Ok), "%s: status %d\n", Tests[i].name, Status);
        ok(Reason == 0, "%s: reason %d\n", Tests[i].name, Reason);
        ok((Result != NULL) == (Tests[i].type == 0), "%s: result %p\n", Tests[i].name, Result);
        if (Result)
            GdipDisposeImage((GpImage *)Result);
        GdipDisposeImage((GpImage *)Damaged);
    }
}

START_TEST(ConvertToEmfPlus)
{
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token;
    int i;

    ok_int(GdiplusStartup(&Token, &Input, NULL), Ok);
    for (i = 0; i < _countof(g_tests); i++)
        TestKind(i);
    TestModes();
    TestArguments();
    TestWindowsMetafile();
    TestDamaged();
    GdiplusShutdown(Token);
}
