/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Playing the records of an old metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The picture of a played metafile is compared with the picture of the same calls on the bitmap itself.
 */

#include "precomp.h"

#define SIZE 100
#define DIB_CX 8
#define DIB_CY 8

typedef void (*DRAW)(HDC hdc);

static WORD Metafile[2048];
static DWORD Used;
static DWORD *Pixels, Played[SIZE * SIZE];
static HDC hdcDib;

static const POINT Points[] = { { 10, 10 }, { 80, 15 }, { 40, 60 }, { 15, 90 }, { 90, 85 }, { 60, 30 }, { 25, 45 } };
static const INT Counts[] = { 3, 4 };
static const char Text[] = "Metafile text";
static const INT Dx[] = { 9, 7, 8, 6, 9, 7, 8, 6, 9, 7, 8, 6, 9 };

static struct
{
    BITMAPINFOHEADER bmih;
    RGBQUAD Colors[16];
    BYTE Bits[DIB_CY][DIB_CX / 2];
} Dib;

static void Compare(const char *Name, HMETAFILE hmf, DRAW Draw)
{
    UINT i, Painted = 0, Different = 0;

    ok(hmf != NULL, "%s: no metafile\n", Name);
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    SaveDC(hdcDib);
    ok(PlayMetaFile(hdcDib, hmf), "%s: PlayMetaFile failed\n", Name);
    RestoreDC(hdcDib, -1);
    GdiFlush();
    memcpy(Played, Pixels, sizeof(Played));
    DeleteMetaFile(hmf);

    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    SaveDC(hdcDib);
    Draw(hdcDib);
    RestoreDC(hdcDib, -1);
    GdiFlush();
    for (i = 0; i < SIZE * SIZE; i++)
    {
        Painted += (Pixels[i] & 0xFFFFFF) != 0xFFFFFF;
        Different += ((Pixels[i] ^ Played[i]) & 0xFFFFFF) != 0;
    }
    ok(Painted != 0, "%s: nothing was painted\n", Name);
    ok(Different == 0, "%s: %u of %u pixels are different\n", Name, Different, Painted);
}

/* Records the calls themselves */
static void RecordCalls(const char *Name, DRAW Draw)
{
    HDC hdc = CreateMetaFileW(NULL);

    ok(hdc != NULL, "%s: CreateMetaFileW failed\n", Name);
    Draw(hdc);
    Compare(Name, CloseMetaFile(hdc), Draw);
}

static void DrawShapes(HDC hdc)
{
    HPEN hpen = CreatePen(PS_SOLID, 2, RGB(200, 0, 0));
    HBRUSH hbr = CreateSolidBrush(RGB(0, 160, 40));
    HGDIOBJ hpenOld, hbrOld;

    hpenOld = SelectObject(hdc, hpen);
    hbrOld = SelectObject(hdc, hbr);
    Rectangle(hdc, 5, 5, 40, 30);
    Ellipse(hdc, 45, 5, 95, 30);
    RoundRect(hdc, 5, 35, 40, 60, 10, 8);
    Arc(hdc, 45, 35, 95, 60, 95, 40, 50, 35);
    Pie(hdc, 5, 65, 40, 95, 40, 70, 10, 65);
    Chord(hdc, 45, 65, 75, 95, 75, 70, 50, 65);
    MoveToEx(hdc, 80, 65, NULL);
    LineTo(hdc, 95, 95);
    SetPixel(hdc, 90, 68, RGB(0, 0, 255));
    SelectObject(hdc, hpenOld);
    SelectObject(hdc, hbrOld);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

static void DrawPolygon(HDC hdc)     { Polygon(hdc, Points, 7); }
static void DrawPolyline(HDC hdc)    { Polyline(hdc, Points, 7); }
static void DrawPolyPolygon(HDC hdc) { PolyPolygon(hdc, Points, Counts, 2); }

static void DrawCoordinates(HDC hdc)
{
    HBRUSH hbr = CreateHatchBrush(HS_DIAGCROSS, RGB(90, 0, 90));
    HGDIOBJ hbrOld;

    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 200, 200, NULL);
    SetWindowOrgEx(hdc, 10, 10, NULL);
    SetViewportExtEx(hdc, 100, 100, NULL);
    SetViewportOrgEx(hdc, 5, 5, NULL);
    OffsetWindowOrgEx(hdc, 2, 4, NULL);
    OffsetViewportOrgEx(hdc, 3, 1, NULL);
    ScaleWindowExtEx(hdc, 3, 4, 3, 4, NULL);
    ScaleViewportExtEx(hdc, 2, 3, 4, 5, NULL);
    IntersectClipRect(hdc, 20, 20, 180, 180);
    ExcludeClipRect(hdc, 60, 60, 90, 90);
    OffsetClipRgn(hdc, 4, 4);
    SetBkMode(hdc, TRANSPARENT);
    SetROP2(hdc, R2_MASKPEN);
    SetPolyFillMode(hdc, WINDING);
    hbrOld = SelectObject(hdc, hbr);
    Rectangle(hdc, 10, 10, 190, 190);
    SelectObject(hdc, hbrOld);
    DeleteObject(hbr);
}

static void DrawTexts(HDC hdc)
{
    static const RECT Rect = { 5, 50, 80, 75 };
    HFONT hfont = CreateFontW(16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Tahoma");
    HGDIOBJ hfontOld = SelectObject(hdc, hfont);

    SetTextColor(hdc, RGB(150, 0, 0));
    SetBkColor(hdc, RGB(220, 220, 100));
    ExtTextOutA(hdc, 2, 2, 0, NULL, Text, 13, NULL);
    ExtTextOutA(hdc, 2, 25, 0, NULL, Text, 13, Dx);
    ExtTextOutA(hdc, 10, 52, ETO_OPAQUE | ETO_CLIPPED, &Rect, Text, 12, Dx);
    ExtTextOutA(hdc, 0, 0, ETO_OPAQUE, &Rect, NULL, 0, NULL);
    SetTextAlign(hdc, TA_RIGHT);
    ExtTextOutA(hdc, 95, 80, 0, NULL, Text, 1, NULL);
    SelectObject(hdc, hfontOld);
    DeleteObject(hfont);
}

static void DrawRegions(HDC hdc)
{
    HRGN hrgn = CreateRectRgn(10, 10, 50, 50), hrgn2 = CreateRectRgn(30, 30, 80, 60);
    HBRUSH hbr = CreateSolidBrush(RGB(0, 90, 200));

    CombineRgn(hrgn, hrgn, hrgn2, RGN_OR);
    FillRgn(hdc, hrgn, hbr);
    OffsetRgn(hrgn, 5, 30);
    FrameRgn(hdc, hrgn, hbr, 3, 2);
    InvertRgn(hdc, hrgn2);
    DeleteObject(hrgn);
    DeleteObject(hrgn2);
    DeleteObject(hbr);
}

static void DrawImages(HDC hdc)
{
    HDC hdcSrc = CreateCompatibleDC(hdcDib);
    HBITMAP hbm = CreateCompatibleBitmap(hdcDib, 20, 20);
    HGDIOBJ hbmOld = SelectObject(hdcSrc, hbm);
    HBRUSH hbr = CreateSolidBrush(RGB(20, 120, 220));
    RECT rc = { 0, 0, 20, 12 };

    PatBlt(hdcSrc, 0, 0, 20, 20, BLACKNESS);
    FillRect(hdcSrc, &rc, hbr);
    BitBlt(hdc, 5, 5, 18, 18, hdcSrc, 1, 1, SRCCOPY);
    StretchBlt(hdc, 30, 5, 40, 30, hdcSrc, 0, 0, 20, 20, SRCCOPY);
    StretchDIBits(hdc, 5, 45, 32, 24, 0, 0, DIB_CX, DIB_CY, Dib.Bits, (BITMAPINFO *)&Dib, DIB_RGB_COLORS, SRCCOPY);
    SetDIBitsToDevice(hdc, 60, 45, DIB_CX, DIB_CY, 0, 0, 0, DIB_CY, Dib.Bits, (BITMAPINFO *)&Dib, DIB_RGB_COLORS);
    SelectObject(hdcSrc, hbmOld);
    DeleteObject(hbm);
    DeleteObject(hbr);
    DeleteDC(hdcSrc);
}

/* The records below are not written by our own metafile DC */

static void StartMetafile(WORD Objects)
{
    METAHEADER *Header = (METAHEADER *)Metafile;

    memset(Metafile, 0, sizeof(Metafile));
    Header->mtType = 1;
    Header->mtHeaderSize = sizeof(*Header) / sizeof(WORD);
    Header->mtVersion = 0x300;
    Header->mtNoObjects = Objects;
    Used = sizeof(*Header) / sizeof(WORD);
}

/* Parms has the words behind the function */
static void AddRecord(WORD Function, const void *Parms, DWORD Words)
{
    METARECORD *Record = (METARECORD *)&Metafile[Used];

    Record->rdSize = 3 + Words;
    Record->rdFunction = Function;
    memcpy(Record->rdParm, Parms, Words * sizeof(WORD));
    Used += 3 + Words;
}

static HMETAFILE EndMetafile(void)
{
    AddRecord(0, NULL, 0);
    ((METAHEADER *)Metafile)->mtSize = Used;
    return SetMetaFileBitsEx(Used * sizeof(WORD), (const BYTE *)Metafile);
}

static void DrawTextOut(HDC hdc)
{
    TextOutA(hdc, 5, 7, Text, 13);
    TextOutA(hdc, 9, 40, Text, 12);
}

static void DrawShortFont(HDC hdc)
{
    HFONT hfont = CreateFontA(-20, 0, 0, 0, 700, TRUE, FALSE, FALSE, 0, 0, 0, NONANTIALIASED_QUALITY, 0, "Arial");
    HGDIOBJ hfontOld = SelectObject(hdc, hfont);

    TextOutA(hdc, 5, 7, Text, 13);
    SelectObject(hdc, hfontOld);
    DeleteObject(hfont);
}

static void DrawPatterns(HDC hdc)
{
    HBRUSH hbr = CreateSolidBrush(RGB(0, 90, 200));
    HGDIOBJ hbrOld = SelectObject(hdc, hbr);
    HRGN hrgn = CreateRectRgn(10, 20, 40, 60);

    PatBlt(hdc, 50, 30, 40, 25, PATCOPY);
    PaintRgn(hdc, hrgn);
    SelectObject(hdc, hbrOld);
    DeleteObject(hrgn);
    DeleteObject(hbr);
}

static void TestOtherRecords(void)
{
    static const struct { WORD Count; char Text[14]; WORD y, x; } TextOut1 = { 13, "Metafile text", 7, 5 };
    static const struct { WORD Count; char Text[12]; WORD y, x; } TextOut2 =
        { 12, { 'M', 'e', 't', 'a', 'f', 'i', 'l', 'e', ' ', 't', 'e', 'x' }, 40, 9 };
    /* The record ends behind the name */
    static const struct { SHORT Numbers[5]; BYTE Bytes[8]; char Name[6]; } Font =
        { { -20, 0, 0, 0, 700 }, { TRUE, FALSE, FALSE, 0, 0, 0, NONANTIALIASED_QUALITY, 0 }, "Arial" };
    static const WORD Zero = 0, One = 1;
    static const WORD Brush[] = { BS_SOLID, 0x5A00, 0x00C8, 0 };
    static const WORD PatBlt1[] = { LOWORD(PATCOPY), HIWORD(PATCOPY), 25, 40, 30, 50 };
    /* A band from line 20 to line 60, in it one stretch from 10 to 40 */
    static const WORD Region[] = { 0, 6, 0x2F6, 0, 0, 1, 2, 10, 20, 40, 60, 2, 20, 60, 10, 40, 2 };

    StartMetafile(2);
    AddRecord(META_CREATEBRUSHINDIRECT, Brush, _countof(Brush));
    AddRecord(META_SELECTOBJECT, &Zero, 1);
    AddRecord(META_PATBLT, PatBlt1, _countof(PatBlt1));
    AddRecord(META_CREATEREGION, Region, _countof(Region));
    AddRecord(META_PAINTREGION, &One, 1);
    Compare("PATBLT, PAINTREGION", EndMetafile(), DrawPatterns);

    StartMetafile(0);
    AddRecord(META_TEXTOUT, &TextOut1, sizeof(TextOut1) / sizeof(WORD));
    AddRecord(META_TEXTOUT, &TextOut2, sizeof(TextOut2) / sizeof(WORD));
    Compare("TEXTOUT", EndMetafile(), DrawTextOut);

    StartMetafile(1);
    AddRecord(META_CREATEFONTINDIRECT, &Font, sizeof(Font) / sizeof(WORD));
    AddRecord(META_SELECTOBJECT, &Zero, 1);
    AddRecord(META_TEXTOUT, &TextOut1, sizeof(TextOut1) / sizeof(WORD));
    Compare("CREATEFONTINDIRECT with a short name", EndMetafile(), DrawShortFont);
}

typedef struct
{
    HGDIOBJ Created, Selected;
} PALETTES;

static int CALLBACK PlayPalette(HDC hdc, HANDLETABLE *pht, METARECORD *pmr, int nObj, LPARAM lParam)
{
    PALETTES *Palettes = (PALETTES *)lParam;

    ok(PlayMetaFileRecord(hdc, pht, pmr, nObj), "record %x was not played\n", pmr->rdFunction);
    if (pmr->rdFunction == META_CREATEPALETTE)
        Palettes->Created = pht->objectHandle[0];
    if (pmr->rdFunction == META_SELECTPALETTE)
    {
        ok(pmr->rdSize == 4, "The record has %lu words\n", pmr->rdSize);
        Palettes->Selected = GetCurrentObject(hdc, OBJ_PAL);
        SelectPalette(hdc, GetStockObject(DEFAULT_PALETTE), FALSE);
    }
    return 1;
}

static void TestPalette(void)
{
    struct { LOGPALETTE Pal; PALETTEENTRY More[3]; } Log =
        { { 0x300, 4, { { 1, 2, 3, 0 } } }, { { 40, 50, 60, 0 }, { 70, 80, 90, 0 }, { 200, 100, 50, 0 } } };
    HPALETTE hpal = CreatePalette(&Log.Pal);
    PALETTES Palettes = { NULL, NULL };
    PALETTEENTRY Entries[4];
    HMETAFILE hmf;
    HDC hdc;

    hdc = CreateMetaFileW(NULL);
    SelectPalette(hdc, hpal, FALSE);
    hmf = CloseMetaFile(hdc);
    ok(EnumMetaFile(hdcDib, hmf, PlayPalette, (LPARAM)&Palettes), "EnumMetaFile failed\n");
    ok(Palettes.Created != NULL, "The palette was not created\n");
    ok(Palettes.Selected == Palettes.Created, "selected %p, created %p\n", Palettes.Selected, Palettes.Created);
    DeleteMetaFile(hmf);
    ok_int(GetPaletteEntries(hpal, 0, 4, Entries), 4);
    DeleteObject(hpal);
}

START_TEST(WmfDrawRecords)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, 32, BI_RGB } };
    HBITMAP hbm;
    HGDIOBJ hbmOld;
    UINT i;

    hdcDib = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdcDib, &bmi, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (!hbm)
        return;
    hbmOld = SelectObject(hdcDib, hbm);

    Dib.bmih.biSize = sizeof(Dib.bmih);
    Dib.bmih.biWidth = DIB_CX;
    Dib.bmih.biHeight = DIB_CY;
    Dib.bmih.biPlanes = 1;
    Dib.bmih.biBitCount = 4;
    Dib.bmih.biSizeImage = sizeof(Dib.Bits);
    Dib.bmih.biClrUsed = 16;
    for (i = 0; i < 16; i++)
    {
        Dib.Colors[i].rgbRed = i * 15;
        Dib.Colors[i].rgbGreen = 240 - i * 9;
        Dib.Colors[i].rgbBlue = i * 77;
    }
    for (i = 0; i < sizeof(Dib.Bits); i++)
        ((BYTE *)Dib.Bits)[i] = i * 29;

    RecordCalls("shapes", DrawShapes);
    RecordCalls("Polygon", DrawPolygon);
    RecordCalls("Polyline", DrawPolyline);
    RecordCalls("PolyPolygon", DrawPolyPolygon);
    RecordCalls("coordinates", DrawCoordinates);
    RecordCalls("text", DrawTexts);
    RecordCalls("regions", DrawRegions);
    RecordCalls("images", DrawImages);
    TestOtherRecords();
    TestPalette();

    SelectObject(hdcDib, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcDib);
}
