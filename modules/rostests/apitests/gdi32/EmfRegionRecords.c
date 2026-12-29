/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Playing the region, brush style, gradient, color space and escape records of an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The regions of the records have more than one rectangle. The hatched objects are looked at, not painted with.
 */

#include "precomp.h"

#define HANDLES 3
#define LAST (HANDLES - 1)
#define RECTS 2

#include <pshpack4.h>
typedef struct
{
    EMR emr;
    DWORD ihPen;
    DWORD offBmi;
    DWORD cbBmi;
    DWORD offBits;
    DWORD cbBits;
    DWORD Style;
    DWORD Width;
    DWORD BrushStyle;
    COLORREF Color;
    DWORD Hatch;
    DWORD NumEntries;
    DWORD Unused;
} EXTPEN_RECORD;

typedef struct
{
    EMR emr;
    RECTL Bounds;
    DWORD cbRgnData;
    RGNDATAHEADER rdh;
    RECT rc[RECTS];
} REGION_RECORD;

typedef struct
{
    EMR emr;
    DWORD cbRgnData;
    DWORD iMode;
    RGNDATAHEADER rdh;
    RECT rc[RECTS];
} CLIP_RECORD;

typedef struct
{
    EMR emr;
    RECTL Bounds;
    DWORD nVer;
    DWORD nTri;
    ULONG ulMode;
    TRIVERTEX Ver[3];
    ULONG Mesh[3];
} GRADIENT_RECORD;

typedef struct
{
    EMR emr;
    INT iEsc;
    INT cjIn;
    INT Code;
    WCHAR Driver[10];
} ESCAPE_RECORD;
#include <poppack.h>

static BYTE Metafile[4096];
static DWORD Used;

static struct
{
    DWORD Records;
    LOGBRUSH Hatched;
    HGDIOBJ Null;
    EXTLOGPEN Pen;
    INT ClipType[2];
    RECT Clip;
    HGDIOBJ Space;
} Seen;

/* The records whose result is looked at, by number. 0 is the header */
enum
{
    REC_HATCHED = 1,
    REC_NULL = 3,
    REC_PEN = 5,
    REC_CLIP = 11,
    REC_NOCLIP = 13,
    REC_SPACE = 17
};

static void AddRecord(void *Record, DWORD Type, DWORD Size)
{
    EMR *emr = Record;

    emr->iType = Type;
    emr->nSize = Size;
    memcpy(Metafile + Used, Record, Size);
    Used += Size;
    ((ENHMETAHEADER *)Metafile)->nRecords++;
}

static void AddIndexRecord(DWORD Type, DWORD Index)
{
    EMRSELECTOBJECT Record;

    Record.ihObject = Index;
    AddRecord(&Record, Type, sizeof(Record));
}

static void AddBrush(UINT Style, COLORREF Color, ULONG Hatch)
{
    EMRCREATEBRUSHINDIRECT Record;

    Record.ihBrush = LAST;
    Record.lb.lbStyle = Style;
    Record.lb.lbColor = Color;
    Record.lb.lbHatch = Hatch;
    AddRecord(&Record, EMR_CREATEBRUSHINDIRECT, sizeof(Record));
}

/* Two squares of 20 pixels at 0 and 30, or one rectangle around them that is 5 pixels higher and lower */
static DWORD MakeRegion(RGNDATAHEADER *Header, RECT *rc, INT Count, INT Top)
{
    if (Count == 2)
    {
        SetRect(&rc[0], 0, Top, 20, Top + 20);
        SetRect(&rc[1], 30, Top, 50, Top + 20);
    }
    else
    {
        SetRect(&rc[0], 0, Top - 5, 60, Top + 25);
    }
    Header->dwSize = sizeof(*Header);
    Header->iType = RDH_RECTANGLES;
    Header->nCount = Count;
    Header->nRgnSize = Count * sizeof(*rc);
    UnionRect(&Header->rcBound, &rc[0], &rc[Count - 1]);
    return sizeof(*Header) + Count * sizeof(*rc);
}

static void AddRegion(DWORD Type, INT Count, INT Top)
{
    REGION_RECORD Record;

    memset(&Record, 0, sizeof(Record));
    Record.cbRgnData = MakeRegion(&Record.rdh, Record.rc, Count, Top);
    AddRecord(&Record, Type, FIELD_OFFSET(REGION_RECORD, rdh) + Record.cbRgnData);
}

/* The square of 20 pixels at 70, or its upper left half */
static void AddGradient(ULONG Mode, INT Top)
{
    static const POINT Corners[] = { { 70, 0 }, { 90, 0 }, { 70, 20 } };
    GRADIENT_RECORD Record;
    UINT i;

    memset(&Record, 0, sizeof(Record));
    SetRect((RECT *)&Record.Bounds, 70, Top, 89, Top + 19);
    Record.nVer = 3;
    Record.nTri = 1;
    Record.ulMode = Mode;
    for (i = 0; i < 3; i++)
    {
        Record.Ver[i].x = Corners[i].x;
        Record.Ver[i].y = Top + Corners[i].y;
        Record.Ver[i].Red = 0x2000;
        Record.Ver[i].Green = 0x4000;
        Record.Ver[i].Blue = 0x6000;
        Record.Mesh[i] = i;
    }
    /* A rectangle has two corners */
    if (Mode != GRADIENT_FILL_TRIANGLE)
        Record.Mesh[0] = 1, Record.Mesh[1] = 2;
    AddRecord(&Record, EMR_GRADIENTFILL,
              Mode == GRADIENT_FILL_TRIANGLE ? sizeof(Record) : FIELD_OFFSET(GRADIENT_RECORD, Mesh[2]));
}

static BOOL StartMetafile(void)
{
    ENHMETAHEADER *Header = (ENHMETAHEADER *)Metafile;
    HENHMETAFILE hemf;

    hemf = CloseEnhMetaFile(CreateEnhMetaFileW(NULL, NULL, NULL, NULL));
    memset(Metafile, 0, sizeof(Metafile));
    if (!GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile))
        return FALSE;
    DeleteEnhMetaFile(hemf);
    Used = Header->nSize;
    Header->nRecords = 1;
    Header->nHandles = HANDLES;
    /* A picture of 100 pixels, in 0.01 mm: played to 100 pixels it keeps its size */
    SetRect((RECT *)&Header->rclBounds, 0, 0, 99, 99);
    Header->rclFrame.left = Header->rclFrame.top = 0;
    Header->rclFrame.right = MulDiv(100 * 100, Header->szlMillimeters.cx, Header->szlDevice.cx);
    Header->rclFrame.bottom = MulDiv(100 * 100, Header->szlMillimeters.cy, Header->szlDevice.cy);
    return TRUE;
}

static int CALLBACK PlayRecord(HDC hdc, HANDLETABLE *pht, const ENHMETARECORD *pemr, int nHandles, LPARAM lParam)
{
    HGDIOBJ Object;
    HRGN hrgn;

    ok(PlayEnhMetaFileRecord(hdc, pht, pemr, nHandles), "record %lu of type %lu failed\n", Seen.Records, pemr->iType);
    Object = nHandles > LAST ? pht->objectHandle[LAST] : NULL;
    switch (Seen.Records)
    {
        case REC_HATCHED:
            GetObjectW(Object, sizeof(Seen.Hatched), &Seen.Hatched);
            break;

        case REC_NULL:
            Seen.Null = Object;
            break;

        case REC_PEN:
            GetObjectW(Object, sizeof(Seen.Pen), &Seen.Pen);
            break;

        case REC_CLIP:
        case REC_NOCLIP:
            hrgn = CreateRectRgn(0, 0, 0, 0);
            Seen.ClipType[Seen.Records == REC_NOCLIP] = GetClipRgn(hdc, hrgn);
            if (Seen.Records == REC_CLIP)
                GetRgnBox(hrgn, &Seen.Clip);
            DeleteObject(hrgn);
            break;

        case REC_SPACE:
            Seen.Space = pht->objectHandle[1];
            break;
    }
    Seen.Records++;
    return 1;
}

START_TEST(EmfRegionRecords)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 100, -100, 1, 32, BI_RGB } };
    static const struct { INT x, y; DWORD Color; } Pixels[] =
    {
        { 10, 10, 0x010203 }, { 25, 10, 0xFFFFFF }, { 40, 10, 0x010203 }, { 55, 10, 0xFFFFFF },
        { 10, 62, 0x000000 }, { 25, 62, 0xFFFFFF }, { 40, 62, 0x000000 }, { 55, 62, 0xFFFFFF },
        { 10, 85, 0x010203 }, { 25, 85, 0xFFFFFF }, { 40, 85, 0x010203 }, { 55, 85, 0xFFFFFF },
        { 25, 32, 0x010203 }, { 55, 32, 0x010203 },
        { 80, 10, 0x204060 }, { 80, 25, 0xFFFFFF }, { 73, 33, 0x204060 }, { 88, 48, 0xFFFFFF }
    };
    HBITMAP hbm, hbmOld;
    HENHMETAFILE hemf;
    EXTPEN_RECORD Pen;
    CLIP_RECORD Clip;
    EMRCREATECOLORSPACE Space;
    ESCAPE_RECORD Escape;
    DWORD *Bits;
    EMREOF Eof;
    RECT rc;
    HDC hdc;
    UINT i;

    if (!StartMetafile())
    {
        skip("No metafile\n");
        return;
    }

    /* 1 to 6: a hatched brush, no brush, a hatched pen */
    AddBrush(BS_HATCHED, RGB(10, 20, 30), HS_CROSS);
    AddIndexRecord(EMR_DELETEOBJECT, LAST);
    AddBrush(BS_NULL, 0, 0);
    AddIndexRecord(EMR_DELETEOBJECT, LAST);
    memset(&Pen, 0, sizeof(Pen));
    Pen.ihPen = LAST;
    Pen.Style = PS_GEOMETRIC | PS_SOLID;
    Pen.Width = 9;
    Pen.BrushStyle = BS_HATCHED;
    Pen.Color = RGB(40, 50, 60);
    Pen.Hatch = HS_VERTICAL;
    AddRecord(&Pen, EMR_EXTCREATEPEN, sizeof(Pen));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 7 to 10: a brush, a painted and an inverted region */
    AddBrush(BS_SOLID, RGB(1, 2, 3), 0);
    AddIndexRecord(EMR_SELECTOBJECT, LAST);
    AddRegion(EMR_PAINTRGN, 2, 0);
    AddRegion(EMR_INVERTRGN, 2, 52);

    /* 11, 12: a rectangle painted through a clipping region */
    memset(&Clip, 0, sizeof(Clip));
    Clip.iMode = RGN_COPY;
    Clip.cbRgnData = MakeRegion(&Clip.rdh, Clip.rc, 2, 75);
    AddRecord(&Clip, EMR_EXTSELECTCLIPRGN, sizeof(Clip));
    AddRegion(EMR_PAINTRGN, 1, 75);

    /* 13, 14: a record without a region ends the clipping */
    memset(&Clip, 0, sizeof(Clip));
    Clip.iMode = RGN_COPY;
    AddRecord(&Clip, EMR_EXTSELECTCLIPRGN, FIELD_OFFSET(CLIP_RECORD, rdh));
    AddRegion(EMR_PAINTRGN, 1, 25);

    /* 15, 16: a rectangle and a triangle of one color, made of vertices */
    AddGradient(GRADIENT_FILL_RECT_H, 0);
    AddGradient(GRADIENT_FILL_TRIANGLE, 30);

    /* 17, 18: a color space */
    memset(&Space, 0, sizeof(Space));
    Space.ihCS = 1;
    Space.lcs.lcsSignature = LCS_SIGNATURE;
    Space.lcs.lcsVersion = 0x400;
    Space.lcs.lcsSize = sizeof(Space.lcs);
    Space.lcs.lcsCSType = LCS_CALIBRATED_RGB;
    Space.lcs.lcsIntent = LCS_GM_IMAGES;
    Space.lcs.lcsGammaRed = Space.lcs.lcsGammaGreen = Space.lcs.lcsGammaBlue = 0x20000;
    AddRecord(&Space, EMR_CREATECOLORSPACE, sizeof(Space));
    AddIndexRecord(EMR_DELETECOLORSPACE, 1);

    /* 19, 20, 21: escapes that ask for an escape, the last one of a driver by its name */
    memset(&Escape, 0, sizeof(Escape));
    Escape.iEsc = QUERYESCSUPPORT;
    Escape.cjIn = sizeof(Escape.Code);
    Escape.Code = GETTECHNOLOGY;
    lstrcpyW(Escape.Driver, L"nodriver");
    AddRecord(&Escape, EMR_EXTESCAPE, FIELD_OFFSET(ESCAPE_RECORD, Driver));
    AddRecord(&Escape, EMR_DRAWESCAPE, FIELD_OFFSET(ESCAPE_RECORD, Driver));
    AddRecord(&Escape, EMR_NAMEDESCAPE, sizeof(Escape));

    /* 22, 23, 24 */
    AddIndexRecord(EMR_SELECTOBJECT, 0x80000000 | WHITE_BRUSH);
    AddIndexRecord(EMR_DELETEOBJECT, LAST);
    Eof.nPalEntries = 0;
    Eof.offPalEntries = 0;
    Eof.nSizeLast = sizeof(Eof);
    AddRecord(&Eof, EMR_EOF, sizeof(Eof));

    ((ENHMETAHEADER *)Metafile)->nBytes = Used;
    hemf = SetEnhMetaFileBits(Used, Metafile);
    ok(hemf != NULL, "SetEnhMetaFileBits failed\n");
    if (!hemf)
        return;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    hbmOld = SelectObject(hdc, hbm);
    PatBlt(hdc, 0, 0, 100, 100, WHITENESS);
    SetRect(&rc, 0, 0, 100, 100);
    memset(&Seen, 0, sizeof(Seen));
    ok(EnumEnhMetaFile(hdc, hemf, PlayRecord, NULL, &rc), "EnumEnhMetaFile failed\n");
    GdiFlush();

    ok(Seen.Space != NULL, "no color space was made\n");
    ok_int(Seen.Records, 25);
    ok_int(Seen.Hatched.lbStyle, BS_HATCHED);
    ok_hex(Seen.Hatched.lbColor, RGB(10, 20, 30));
    ok_int((INT)Seen.Hatched.lbHatch, HS_CROSS);
    ok_ptr(Seen.Null, GetStockObject(NULL_BRUSH));
    ok_hex(Seen.Pen.elpPenStyle, PS_GEOMETRIC | PS_SOLID);
    ok_int(Seen.Pen.elpWidth, 9);
    ok_int(Seen.Pen.elpBrushStyle, BS_HATCHED);
    ok_hex(Seen.Pen.elpColor, RGB(40, 50, 60));
    ok_int((INT)Seen.Pen.elpHatch, HS_VERTICAL);
    ok_int(Seen.ClipType[0], 1);
    ok(abs(Seen.Clip.left) <= 1 && abs(Seen.Clip.top - 75) <= 1 && abs(Seen.Clip.right - 50) <= 1 &&
       abs(Seen.Clip.bottom - 95) <= 1, "the clipping is %s\n", wine_dbgstr_rect(&Seen.Clip));
    ok_int(Seen.ClipType[1], 0);

    for (i = 0; i < ARRAYSIZE(Pixels); i++)
    {
        DWORD Color = Bits[Pixels[i].y * 100 + Pixels[i].x] & 0xFFFFFF;

        ok(Color == Pixels[i].Color, "pixel %d,%d is %06lx, expected %06lx\n",
           Pixels[i].x, Pixels[i].y, Color, Pixels[i].Color);
    }

    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    DeleteEnhMetaFile(hemf);
}
