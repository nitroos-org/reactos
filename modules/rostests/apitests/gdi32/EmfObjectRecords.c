/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Playing the object records of an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Every record that creates, selects, changes or deletes an object names it by its index in the handle table.
 * The objects here use the last index of the table.
 */

#include "precomp.h"

#define HANDLES 4
#define LAST (HANDLES - 1)
#define PEN_ENTRIES 3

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
    DWORD Entries[PEN_ENTRIES];
} EXTPEN_RECORD;

typedef struct
{
    EMR emr;
    DWORD ihPal;
    WORD Version;
    WORD NumEntries;
    PALETTEENTRY Entries[4];
} PALETTE_RECORD;

typedef struct
{
    EMR emr;
    DWORD ihPal;
    DWORD Start;
    DWORD NumEntries;
    PALETTEENTRY Entries[2];
} SETENTRIES_RECORD;

typedef struct
{
    EMR emr;
    DWORD ihBrush;
    DWORD Usage;
    DWORD offBmi;
    DWORD cbBmi;
    DWORD offBits;
    DWORD cbBits;
    BITMAPINFOHEADER bmih;
    RGBQUAD Colors[2];
    DWORD Bits[8];
} BRUSH_RECORD;

typedef struct
{
    EMR emr;
    RECTL Bounds;
    DWORD cbRgnData;
    DWORD ihBrush;
    RGNDATAHEADER rdh;
    RECT rc;
} FILLRGN_RECORD;

typedef struct
{
    EMR emr;
    RECTL Bounds;
    DWORD cbRgnData;
    DWORD ihBrush;
    SIZEL Stroke;
    RGNDATAHEADER rdh;
    RECT rc;
} FRAMERGN_RECORD;
#include <poppack.h>

static BYTE Metafile[4096];
static DWORD Used;

/* What the callback saw after it had played the record with the given number */
static struct
{
    DWORD ObjectType[32];
    HGDIOBJ Object[32];
    HGDIOBJ Current[32];
    LONG Data[32][4];
    INT DataSize[32];
    INT Handles;
} Seen;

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

static BOOL StartMetafile(void)
{
    ENHMETAHEADER *Header = (ENHMETAHEADER *)Metafile;
    HENHMETAFILE hemf;
    HDC hdc;

    hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    hemf = CloseEnhMetaFile(hdc);
    memset(Metafile, 0, sizeof(Metafile));
    if (!GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile))
        return FALSE;
    DeleteEnhMetaFile(hemf);
    Used = Header->nSize;
    Header->nRecords = 1;
    Header->nHandles = HANDLES;
    /* A picture of 100 pixels, in 0.01 mm: played to 100 pixels it keeps its size */
    Header->rclFrame.left = Header->rclFrame.top = 0;
    Header->rclFrame.right = MulDiv(100 * 100, Header->szlMillimeters.cx, Header->szlDevice.cx);
    Header->rclFrame.bottom = MulDiv(100 * 100, Header->szlMillimeters.cy, Header->szlDevice.cy);
    return TRUE;
}

static HENHMETAFILE EndMetafile(void)
{
    ENHMETAHEADER *Header = (ENHMETAHEADER *)Metafile;
    EMREOF Eof;

    Eof.nPalEntries = 0;
    Eof.offPalEntries = 0;
    Eof.nSizeLast = sizeof(Eof);
    AddRecord(&Eof, EMR_EOF, sizeof(Eof));
    Header->nBytes = Used;
    return SetEnhMetaFileBits(Used, Metafile);
}

static int CALLBACK PlayRecord(HDC hdc, HANDLETABLE *pht, const ENHMETARECORD *pemr, int nHandles, LPARAM lParam)
{
    UINT *Number = (UINT *)lParam;
    UINT i = *Number;

    ok(PlayEnhMetaFileRecord(hdc, pht, pemr, nHandles), "record %u of type %lu failed\n", i, pemr->iType);
    Seen.Handles = nHandles;
    if (i < ARRAYSIZE(Seen.Object) && nHandles > LAST)
    {
        Seen.Object[i] = pht->objectHandle[LAST];
        Seen.ObjectType[i] = Seen.Object[i] ? GetObjectType(Seen.Object[i]) : 0;
        if (Seen.ObjectType[i] == OBJ_PAL)
        {
            WORD Count = 0;

            GetObjectW(Seen.Object[i], sizeof(Count), &Count);
            Seen.DataSize[i] = Count;
            GetPaletteEntries(Seen.Object[i], 0, 4, (PALETTEENTRY *)Seen.Data[i]);
        }
        else if (Seen.ObjectType[i] == OBJ_EXTPEN)
        {
            union
            {
                EXTLOGPEN elp;
                BYTE Buffer[sizeof(EXTLOGPEN) + PEN_ENTRIES * sizeof(DWORD)];
            } Pen;

            memset(&Pen, 0, sizeof(Pen));
            GetObjectW(Seen.Object[i], sizeof(Pen), &Pen);
            Seen.DataSize[i] = Pen.elp.elpNumEntries;
            memcpy(Seen.Data[i], Pen.elp.elpStyleEntry, PEN_ENTRIES * sizeof(DWORD));
        }
        Seen.Current[i] = GetCurrentObject(hdc, OBJ_BRUSH);
    }
    (*Number)++;
    return 1;
}

static void FillRegion(RGNDATAHEADER *Header, RECT *rc, INT Left, INT Top, INT Right, INT Bottom)
{
    SetRect(rc, Left, Top, Right, Bottom);
    Header->dwSize = sizeof(*Header);
    Header->iType = RDH_RECTANGLES;
    Header->nCount = 1;
    Header->nRgnSize = sizeof(*rc);
    Header->rcBound = *rc;
}

START_TEST(EmfObjectRecords)
{
    static const DWORD Entries[PEN_ENTRIES] = { 7, 3, 5 };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 100, -100, 1, 32, BI_RGB } };
    EMREXTCREATEFONTINDIRECTW Font;
    EMRCREATEBRUSHINDIRECT Brush;
    SETENTRIES_RECORD SetEntries;
    FRAMERGN_RECORD FrameRegion;
    EMRRESIZEPALETTE Resize;
    FILLRGN_RECORD FillRgnRecord;
    PALETTE_RECORD Palette;
    BRUSH_RECORD Pattern;
    EXTPEN_RECORD ExtPen;
    EMRCREATEPEN Pen;
    HBITMAP hbm, hbmOld;
    HENHMETAFILE hemf;
    DWORD *Bits;
    UINT i, Number = 0;
    RECT rc;
    HDC hdc;

    if (!StartMetafile())
    {
        skip("No metafile\n");
        return;
    }

    /* Record 0 is the header. 1, 2: a pen */
    memset(&Pen, 0, sizeof(Pen));
    Pen.ihPen = LAST;
    Pen.lopn.lopnStyle = PS_SOLID;
    Pen.lopn.lopnWidth.x = 3;
    AddRecord(&Pen, EMR_CREATEPEN, sizeof(Pen));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 3, 4: an extended pen with a style of its own */
    memset(&ExtPen, 0, sizeof(ExtPen));
    ExtPen.ihPen = LAST;
    ExtPen.Style = PS_GEOMETRIC | PS_USERSTYLE;
    ExtPen.Width = 9;
    ExtPen.BrushStyle = BS_SOLID;
    ExtPen.NumEntries = PEN_ENTRIES;
    memcpy(ExtPen.Entries, Entries, sizeof(Entries));
    AddRecord(&ExtPen, EMR_EXTCREATEPEN, sizeof(ExtPen));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 5, 6: a font */
    memset(&Font, 0, sizeof(Font));
    Font.ihFont = LAST;
    Font.elfw.elfLogFont.lfHeight = -20;
    lstrcpyW(Font.elfw.elfLogFont.lfFaceName, L"Arial");
    AddRecord(&Font, EMR_EXTCREATEFONTINDIRECTW, sizeof(Font));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 7 to 10: a palette, two of its entries changed, then cut to two entries */
    memset(&Palette, 0, sizeof(Palette));
    Palette.ihPal = LAST;
    Palette.Version = 0x300;
    Palette.NumEntries = 4;
    for (i = 0; i < 4; i++)
        Palette.Entries[i].peRed = 10 + i;
    AddRecord(&Palette, EMR_CREATEPALETTE, sizeof(Palette));
    memset(&SetEntries, 0, sizeof(SetEntries));
    SetEntries.ihPal = LAST;
    SetEntries.Start = 1;
    SetEntries.NumEntries = 2;
    SetEntries.Entries[0].peRed = 50;
    SetEntries.Entries[1].peRed = 51;
    AddRecord(&SetEntries, EMR_SETPALETTEENTRIES, sizeof(SetEntries));
    Resize.ihPal = LAST;
    Resize.cEntries = 2;
    AddRecord(&Resize, EMR_RESIZEPALETTE, sizeof(Resize));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 11 to 14: two pattern brushes */
    memset(&Pattern, 0, sizeof(Pattern));
    Pattern.ihBrush = LAST;
    Pattern.Usage = DIB_RGB_COLORS;
    Pattern.offBmi = FIELD_OFFSET(BRUSH_RECORD, bmih);
    Pattern.cbBmi = sizeof(Pattern.bmih) + sizeof(Pattern.Colors);
    Pattern.offBits = FIELD_OFFSET(BRUSH_RECORD, Bits);
    Pattern.cbBits = sizeof(Pattern.Bits);
    Pattern.bmih.biSize = sizeof(Pattern.bmih);
    Pattern.bmih.biWidth = Pattern.bmih.biHeight = 8;
    Pattern.bmih.biPlanes = Pattern.bmih.biBitCount = 1;
    Pattern.Colors[1].rgbRed = Pattern.Colors[1].rgbGreen = Pattern.Colors[1].rgbBlue = 255;
    AddRecord(&Pattern, EMR_CREATEDIBPATTERNBRUSHPT, sizeof(Pattern));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);
    AddRecord(&Pattern, EMR_CREATEMONOBRUSH, sizeof(Pattern));
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    /* 15 to 20: a brush, used for two regions, selected and deleted */
    memset(&Brush, 0, sizeof(Brush));
    Brush.ihBrush = LAST;
    Brush.lb.lbStyle = BS_SOLID;
    Brush.lb.lbColor = RGB(1, 2, 3);
    AddRecord(&Brush, EMR_CREATEBRUSHINDIRECT, sizeof(Brush));
    memset(&FillRgnRecord, 0, sizeof(FillRgnRecord));
    FillRgnRecord.ihBrush = LAST;
    FillRgnRecord.cbRgnData = sizeof(FillRgnRecord.rdh) + sizeof(FillRgnRecord.rc);
    FillRegion(&FillRgnRecord.rdh, &FillRgnRecord.rc, 0, 0, 20, 20);
    AddRecord(&FillRgnRecord, EMR_FILLRGN, sizeof(FillRgnRecord));
    memset(&FrameRegion, 0, sizeof(FrameRegion));
    FrameRegion.ihBrush = LAST;
    FrameRegion.cbRgnData = sizeof(FrameRegion.rdh) + sizeof(FrameRegion.rc);
    FrameRegion.Stroke.cx = FrameRegion.Stroke.cy = 5;
    FillRegion(&FrameRegion.rdh, &FrameRegion.rc, 40, 40, 80, 80);
    AddRecord(&FrameRegion, EMR_FRAMERGN, sizeof(FrameRegion));
    AddIndexRecord(EMR_SELECTOBJECT, LAST);
    AddIndexRecord(EMR_SELECTOBJECT, 0x80000000 | GRAY_BRUSH);
    AddIndexRecord(EMR_DELETEOBJECT, LAST);

    hemf = EndMetafile();
    ok(hemf != NULL, "SetEnhMetaFileBits failed\n");
    if (!hemf)
        return;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    hbmOld = SelectObject(hdc, hbm);
    PatBlt(hdc, 0, 0, 100, 100, WHITENESS);
    SetRect(&rc, 0, 0, 100, 100);
    ok(EnumEnhMetaFile(hdc, hemf, PlayRecord, &Number, &rc), "EnumEnhMetaFile failed\n");
    GdiFlush();

    ok_int(Number, 22);
    ok_int(Seen.Handles, HANDLES);
    ok_int(Seen.ObjectType[1], OBJ_PEN);
    ok_ptr(Seen.Object[2], NULL);
    ok_int(Seen.ObjectType[3], OBJ_EXTPEN);
    ok_int(Seen.DataSize[3], PEN_ENTRIES);
    for (i = 0; i < PEN_ENTRIES; i++)
        ok(Seen.Data[3][i] == (LONG)Entries[i], "style entry %u is %ld, expected %lu\n", i, Seen.Data[3][i], Entries[i]);
    ok_ptr(Seen.Object[4], NULL);
    ok_int(Seen.ObjectType[5], OBJ_FONT);
    ok_ptr(Seen.Object[6], NULL);
    ok_int(Seen.ObjectType[7], OBJ_PAL);
    ok_int(Seen.DataSize[7], 4);
    ok_int(Seen.Data[7][3], 13);
    ok_int(Seen.DataSize[8], 4);
    ok_int(Seen.Data[8][0], 10);
    ok_int(Seen.Data[8][1], 50);
    ok_int(Seen.Data[8][2], 51);
    ok_int(Seen.Data[8][3], 13);
    ok_int(Seen.ObjectType[9], OBJ_PAL);
    ok_ptr(Seen.Object[10], NULL);
    ok_int(Seen.ObjectType[11], OBJ_BRUSH);
    ok_ptr(Seen.Object[12], NULL);
    ok_int(Seen.ObjectType[13], OBJ_BRUSH);
    ok_ptr(Seen.Object[14], NULL);
    ok_int(Seen.ObjectType[15], OBJ_BRUSH);
    ok(Seen.Current[17] != Seen.Object[15], "the brush is selected too early\n");
    ok_ptr(Seen.Current[18], Seen.Object[15]);
    ok_ptr(Seen.Current[19], GetStockObject(GRAY_BRUSH));
    ok_ptr(Seen.Object[20], NULL);

    /* The filled region, the frame of the other region, and what lies inside that frame */
    ok_hex(Bits[10 * 100 + 10] & 0xFFFFFF, 0x010203);
    ok_hex(Bits[42 * 100 + 60] & 0xFFFFFF, 0x010203);
    ok_hex(Bits[60 * 100 + 60] & 0xFFFFFF, 0xFFFFFF);

    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    DeleteEnhMetaFile(hemf);
}
