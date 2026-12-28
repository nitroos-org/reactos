/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the DC after drawing a metafile into which another EMF+ metafile was played
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <objbase.h>
#include <gdiplus.h>

static void
Fill(GpGraphics *Graphics, ARGB Color, INT Position)
{
    GpSolidFill *Brush = NULL;

    ok_int(GdipCreateSolidFill(Color, &Brush), Ok);
    ok_int(GdipFillRectangleI(Graphics, (GpBrush *)Brush, Position, Position, 20, 20), Ok);
    GdipDeleteBrush((GpBrush *)Brush);
}

static GpMetafile *
Record(HDC Reference, const WCHAR *Description, GpGraphics **Graphics)
{
    GpRectF Frame = { 0.0f, 0.0f, 200.0f, 200.0f };
    GpMetafile *Metafile = NULL;

    ok_int(GdipRecordMetafile(Reference, EmfTypeEmfPlusDual, &Frame, MetafileFrameUnitPixel,
                              Description, &Metafile), Ok);
    if (Metafile)
        ok_int(GdipGetImageGraphicsContext((GpImage *)Metafile, Graphics), Ok);
    return Metafile;
}

/* the level the next SaveDC returns */
static INT
Depth(HDC hdc)
{
    INT Level = SaveDC(hdc);

    RestoreDC(hdc, Level);
    return Level;
}

static BOOL CALLBACK
PlayRecord(EmfPlusRecordType Type, UINT Flags, UINT Size, const BYTE *Data, VOID *Metafile)
{
    GdipPlayMetafileRecord((const GpMetafile *)Metafile, Type, Flags, Size, Data);
    return TRUE;
}

/*
 * In a GetDC section of a recording: SaveDC or not, change the DC, play an EMF+ metafile there
 * with GDI or not, RestoreDC or not. The recording is then drawn with DrawImage, or enumerated
 * by a callback that plays every record. Records after a played EMF+ metafile are left out, a
 * RestoreDC among them; the DC that was drawn on is unchanged all the same.
 */
static void
TestDraw(BOOL Nested, BOOL Save, BOOL Restore, BOOL Enumerate)
{
    static const XFORM Transform = { 1.0f, 0.0f, 0.0f, 1.0f, 7.0f, 9.0f };
    static const XFORM Inside = { 1.0f, 0.0f, 0.0f, 1.0f, 30.0f, 40.0f };
    RECT Rect = { 20, 20, 120, 120 };
    HDC Reference, hdc, Target;
    GpMetafile *Inner, *Outer;
    GpGraphics *Graphics = NULL;
    HENHMETAFILE Emf = NULL;
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), 400, -400, 1, 32, BI_RGB } };
    HBITMAP Bitmap;
    HGDIOBJ Brush;
    XFORM Current;
    void *Bits;
    INT i, Before;

    Reference = CreateCompatibleDC(NULL);

    Inner = Record(Reference, L"inner", &Graphics);
    if (!Inner)
    {
        skip("No metafile\n");
        DeleteDC(Reference);
        return;
    }
    Fill(Graphics, 0xffff0000, 10);
    Fill(Graphics, 0xff0000ff, 60);
    GdipDeleteGraphics(Graphics);
    ok_int(GdipGetHemfFromMetafile(Inner, &Emf), Ok);
    GdipDisposeImage((GpImage *)Inner);

    Outer = Record(Reference, L"outer", &Graphics);
    Fill(Graphics, 0xff00ff00, 150);
    ok_int(GdipGetDC(Graphics, &hdc), Ok);
    if (Save)
        ok(SaveDC(hdc) != 0, "SaveDC failed\n");
    SetGraphicsMode(hdc, GM_ADVANCED);
    SetWorldTransform(hdc, &Inside);
    SetTextColor(hdc, RGB(1, 2, 3));
    SelectObject(hdc, GetStockObject(GRAY_BRUSH));
    if (Nested)
        ok(PlayEnhMetaFile(hdc, Emf, &Rect), "PlayEnhMetaFile failed\n");
    if (Restore)
        ok(RestoreDC(hdc, -1), "RestoreDC failed\n");
    ok_int(GdipReleaseDC(Graphics, hdc), Ok);
    GdipDeleteGraphics(Graphics);
    DeleteEnhMetaFile(Emf);

    Target = CreateCompatibleDC(NULL);
    Bitmap = CreateDIBSection(Target, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    SelectObject(Target, Bitmap);
    SetGraphicsMode(Target, GM_ADVANCED);
    Brush = GetCurrentObject(Target, OBJ_BRUSH);

    /* twice, as a caller that saves its DC, sets a transform, draws and restores one level */
    for (i = 0; i < 2; i++)
    {
        SaveDC(Target);
        SetWorldTransform(Target, &Transform);
        Before = Depth(Target);

        ok_int(GdipCreateFromHDC(Target, &Graphics), Ok);
        if (Enumerate)
        {
            GpRectF Destination = { 30.0f, 40.0f, 200.0f, 200.0f };

            ok_int(GdipEnumerateMetafileDestRect(Graphics, Outer, &Destination, PlayRecord,
                                                 Outer, NULL), Ok);
        }
        else
        {
            ok_int(GdipDrawImageRectI(Graphics, (GpImage *)Outer, 30, 40, 200, 200), Ok);
        }
        GdipDeleteGraphics(Graphics);

        ok(Depth(Target) == Before, "Draw %d: depth %d, was %d\n", i, Depth(Target), Before);
        GetWorldTransform(Target, &Current);
        ok(Current.eDx == 7.0f && Current.eDy == 9.0f, "Draw %d: offset %.1f,%.1f\n",
           i, Current.eDx, Current.eDy);
        ok(GetTextColor(Target) == RGB(0, 0, 0), "Draw %d: text colour %lx\n", i, GetTextColor(Target));
        ok(GetCurrentObject(Target, OBJ_BRUSH) == Brush, "Draw %d: brush changed\n", i);
        ok(GetMapMode(Target) == MM_TEXT, "Draw %d: map mode %d\n", i, GetMapMode(Target));

        ok(RestoreDC(Target, -1), "Draw %d: RestoreDC failed\n", i);
        GetWorldTransform(Target, &Current);
        ok(Current.eDx == 0.0f && Current.eDy == 0.0f, "Draw %d: offset after restore %.1f,%.1f\n",
           i, Current.eDx, Current.eDy);
    }

    DeleteDC(Target);
    DeleteObject(Bitmap);
    GdipDisposeImage((GpImage *)Outer);
    DeleteDC(Reference);
}

START_TEST(NestedMetafile)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    BOOL Enumerate;
    UINT i;

    ok_int(GdiplusStartup(&Token, &Input, NULL), Ok);

    for (Enumerate = FALSE; Enumerate <= TRUE; Enumerate++)
    {
        /* nested, saved, restored */
        static const BOOL Cases[][3] =
        {
            { TRUE, TRUE, TRUE }, { TRUE, TRUE, FALSE }, { TRUE, FALSE, FALSE },
            { FALSE, TRUE, TRUE }, { FALSE, TRUE, FALSE }, { FALSE, FALSE, FALSE }
        };

        for (i = 0; i < _countof(Cases); i++)
        {
            winetest_push_context("%s %d%d%d", Enumerate ? "enumerate" : "draw",
                                  Cases[i][0], Cases[i][1], Cases[i][2]);
            TestDraw(Cases[i][0], Cases[i][1], Cases[i][2], Enumerate);
            winetest_pop_context();
        }
    }

    GdiplusShutdown(Token);
}
