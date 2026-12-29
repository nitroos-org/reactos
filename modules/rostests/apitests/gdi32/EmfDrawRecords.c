/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Recording and playing the point, text and image records of an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The picture of a played record is compared with the picture of the same call on the bitmap itself.
 */

#include "precomp.h"

#define SIZE 100
#define DIB_CX 4
#define DIB_CY 8

typedef void (*DRAW)(HDC hdc);

static BYTE Metafile[8192];
static DWORD Used;
static DWORD *Pixels, Played[SIZE * SIZE];
static HDC hdcDib;

static const POINT Points[] = { { 10, 10 }, { 80, 15 }, { 40, 60 }, { 15, 90 }, { 90, 85 }, { 60, 30 }, { 25, 45 } };
static const DWORD Counts[] = { 3, 4 };
static const BYTE Types[] = { PT_MOVETO, PT_LINETO, PT_LINETO | PT_CLOSEFIGURE, PT_MOVETO, PT_BEZIERTO, PT_BEZIERTO,
                              PT_BEZIERTO };
static const INT Dx[] = { 12, 20, 9 };
static const INT DxDy[] = { 12, 5, 20, -11, 9, 3 };
static const RECT TextRect = { 5, 20, 70, 60 };

static struct
{
    BITMAPINFOHEADER bmih;
    DWORD Bits[DIB_CX * DIB_CY];
} Dib;

/* The metafile covers the whole device: played to a rectangle of that size a unit is one pixel */
static void SetFrame(void)
{
    ENHMETAHEADER *Header = (ENHMETAHEADER *)Metafile;

    Header->rclFrame.left = Header->rclFrame.top = 0;
    Header->rclFrame.right = Header->szlMillimeters.cx * 100;
    Header->rclFrame.bottom = Header->szlMillimeters.cy * 100;
}

static void StartMetafile(void)
{
    HENHMETAFILE hemf = CloseEnhMetaFile(CreateEnhMetaFileW(NULL, NULL, NULL, NULL));

    memset(Metafile, 0, sizeof(Metafile));
    GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile);
    DeleteEnhMetaFile(hemf);
    Used = ((ENHMETAHEADER *)Metafile)->nSize;
    ((ENHMETAHEADER *)Metafile)->nRecords = 1;
}

static void AddRecord(const void *Record, DWORD Size)
{
    memcpy(Metafile + Used, Record, Size);
    Used += Size;
    ((ENHMETAHEADER *)Metafile)->nRecords++;
}

static void Compare(const char *Name, DRAW Draw)
{
    const ENHMETAHEADER *Header = (const ENHMETAHEADER *)Metafile;
    UINT i, Painted = 0, Different = 0;
    HENHMETAFILE hemf;
    RECT rc;

    SetFrame();
    SetRect(&rc, 0, 0, Header->szlDevice.cx, Header->szlDevice.cy);
    hemf = SetEnhMetaFileBits(Header->nBytes, Metafile);
    ok(hemf != NULL, "%s: SetEnhMetaFileBits failed\n", Name);
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    ok(PlayEnhMetaFile(hdcDib, hemf, &rc), "%s: PlayEnhMetaFile failed\n", Name);
    GdiFlush();
    memcpy(Played, Pixels, sizeof(Played));
    DeleteEnhMetaFile(hemf);

    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    Draw(hdcDib);
    GdiFlush();
    for (i = 0; i < SIZE * SIZE; i++)
    {
        Painted += (Pixels[i] & 0xFFFFFF) != 0xFFFFFF;
        Different += ((Pixels[i] ^ Played[i]) & 0xFFFFFF) != 0;
    }
    ok(Painted != 0, "%s: nothing was painted\n", Name);
    ok(Different == 0, "%s: %u of %u pixels are different\n", Name, Different, Painted);
}

static void EndMetafile(const char *Name, DRAW Draw)
{
    EMREOF Eof = { { EMR_EOF, sizeof(Eof) }, 0, 0, sizeof(Eof) };

    AddRecord(&Eof, sizeof(Eof));
    ((ENHMETAHEADER *)Metafile)->nBytes = Used;
    Compare(Name, Draw);
}

/* Records the call itself */
static void RecordCall(const char *Name, DRAW Draw)
{
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    HENHMETAFILE hemf;

    Draw(hdc);
    hemf = CloseEnhMetaFile(hdc);
    ok(GetEnhMetaFileBits(hemf, 0, NULL) <= sizeof(Metafile), "%s: too large\n", Name);
    memset(Metafile, 0, sizeof(Metafile));
    GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile);
    DeleteEnhMetaFile(hemf);
    Compare(Name, Draw);
}

static void DrawPolygon(HDC hdc)      { Polygon(hdc, Points, 7); }
static void DrawPolyline(HDC hdc)     { Polyline(hdc, Points, 7); }
static void DrawPolylineTo(HDC hdc)   { MoveToEx(hdc, 50, 5, NULL); PolylineTo(hdc, Points, 7); }
static void DrawPolyBezier(HDC hdc)   { PolyBezier(hdc, Points, 7); }
static void DrawPolyBezierTo(HDC hdc) { MoveToEx(hdc, 50, 5, NULL); PolyBezierTo(hdc, Points, 6); }
static void DrawPolyPolygon(HDC hdc)  { PolyPolygon(hdc, Points, (const INT *)Counts, 2); }
static void DrawPolyPolyline(HDC hdc) { PolyPolyline(hdc, Points, Counts, 2); }
static void DrawPolyDraw(HDC hdc)     { PolyDraw(hdc, Points, Types, 7); }

static void TestPoints(void)
{
    static const struct
    {
        const char *Name;
        DWORD Type, Type16, Count;
        BOOL Move, Poly;
        DRAW Draw;
    } Tests[] =
    {
        { "polygon", EMR_POLYGON, EMR_POLYGON16, 7, FALSE, FALSE, DrawPolygon },
        { "polyline", EMR_POLYLINE, EMR_POLYLINE16, 7, FALSE, FALSE, DrawPolyline },
        { "polyline to", EMR_POLYLINETO, EMR_POLYLINETO16, 7, TRUE, FALSE, DrawPolylineTo },
        { "Bezier", EMR_POLYBEZIER, EMR_POLYBEZIER16, 7, FALSE, FALSE, DrawPolyBezier },
        { "Bezier to", EMR_POLYBEZIERTO, EMR_POLYBEZIERTO16, 6, TRUE, FALSE, DrawPolyBezierTo },
        { "polygons", EMR_POLYPOLYGON, EMR_POLYPOLYGON16, 7, FALSE, TRUE, DrawPolyPolygon },
        { "polylines", EMR_POLYPOLYLINE, EMR_POLYPOLYLINE16, 7, FALSE, TRUE, DrawPolyPolyline },
        { "lines and Beziers", 0, EMR_POLYDRAW16, 7, FALSE, FALSE, DrawPolyDraw },
    };
    EMRMOVETOEX Move = { { EMR_MOVETOEX, sizeof(Move) }, { 50, 5 } };
    DWORD Record[40], i, j, k, n;
    char Name[64];
    POINTS pts;

    for (i = 0; i < ARRAYSIZE(Tests) * 2; i++)
    {
        const BOOL Short = i & 1;

        k = i / 2;
        if (!Short && !Tests[k].Type)
            continue;
        memset(Record, 0, sizeof(Record));
        Record[0] = Short ? Tests[k].Type16 : Tests[k].Type;
        Record[4] = Record[5] = SIZE - 1;
        n = 6;
        if (Tests[k].Poly)
            Record[n++] = ARRAYSIZE(Counts);
        Record[n++] = Tests[k].Count;
        if (Tests[k].Poly)
        {
            Record[n++] = Counts[0];
            Record[n++] = Counts[1];
        }
        for (j = 0; j < Tests[k].Count; j++)
        {
            if (Short)
            {
                pts.x = (SHORT)Points[j].x;
                pts.y = (SHORT)Points[j].y;
                memcpy(&Record[n++], &pts, sizeof(pts));
                continue;
            }
            Record[n++] = Points[j].x;
            Record[n++] = Points[j].y;
        }
        if (Record[0] == EMR_POLYDRAW16)
        {
            memcpy(&Record[n], Types, sizeof(Types));
            n += 2;
        }
        Record[1] = n * sizeof(DWORD);

        StartMetafile();
        if (Tests[k].Move)
            AddRecord(&Move, sizeof(Move));
        AddRecord(Record, Record[1]);
        sprintf(Name, "%s, %u bits", Tests[k].Name, Short ? 16 : 32);
        EndMetafile(Name, Tests[k].Draw);
    }
}

static void DrawText3(HDC hdc)   { ExtTextOutW(hdc, 10, 30, 0, NULL, L"abc", 3, Dx); }
static void DrawTextPdy(HDC hdc) { ExtTextOutW(hdc, 10, 40, ETO_PDY, NULL, L"abc", 3, DxDy); }
static void DrawRect(HDC hdc)    { SetBkColor(hdc, RGB(1, 2, 3)); ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &TextRect, L"", 0, NULL);
                                   SetBkColor(hdc, RGB(255, 255, 255)); }
static void DrawTexts(HDC hdc)   { ExtTextOutW(hdc, 10, 10, 0, NULL, L"abc", 3, Dx);
                                   ExtTextOutW(hdc, 10, 50, ETO_CLIPPED, &TextRect, L"ab", 2, Dx); }

static void FillText(EMRTEXT *Text, INT y, DWORD nChars, DWORD fOptions, DWORD offString, DWORD offDx)
{
    Text->ptlReference.x = 10;
    Text->ptlReference.y = y;
    Text->nChars = nChars;
    Text->fOptions = fOptions;
    Text->offString = offString;
    Text->offDx = offDx;
    memcpy(&Text->rcl, &TextRect, sizeof(TextRect));
}

static void TestText(void)
{
    static const struct
    {
        const char *Name;
        DWORD Type, nChars, fOptions, cbDx;
        DRAW Draw;
    } Tests[] =
    {
        { "EMR_EXTTEXTOUTW", EMR_EXTTEXTOUTW, 3, 0, sizeof(Dx), DrawText3 },
        { "EMR_EXTTEXTOUTA", EMR_EXTTEXTOUTA, 3, 0, sizeof(Dx), DrawText3 },
        { "EMR_EXTTEXTOUTW, ETO_PDY", EMR_EXTTEXTOUTW, 3, ETO_PDY, sizeof(DxDy), DrawTextPdy },
        { "EMR_EXTTEXTOUTA, ETO_PDY", EMR_EXTTEXTOUTA, 3, ETO_PDY, sizeof(DxDy), DrawTextPdy },
        { "EMR_EXTTEXTOUTW, no characters", EMR_EXTTEXTOUTW, 0, ETO_OPAQUE, 0, DrawRect },
    };
    struct
    {
        EMREXTTEXTOUTW Text;
        BYTE Data[8 + sizeof(DxDy)];
    } Record;
    struct
    {
        EMRPOLYTEXTOUTW Texts;
        EMRTEXT Second;
        BYTE Data[8];
        INT Dx[3];
    } PolyRecord;
    EMRSETBKCOLOR Color = { { EMR_SETBKCOLOR, sizeof(Color) }, RGB(1, 2, 3) };
    const void *String;
    DWORD i;

    for (i = 0; i < ARRAYSIZE(Tests); i++)
    {
        String = Tests[i].Type == EMR_EXTTEXTOUTA ? (const void *)"abc" : (const void *)L"abc";
        memset(&Record, 0, sizeof(Record));
        Record.Text.emr.iType = Tests[i].Type;
        Record.Text.emr.nSize = sizeof(Record.Text) + (Tests[i].nChars ? 8 : 0) + Tests[i].cbDx;
        Record.Text.iGraphicsMode = GM_ADVANCED;
        FillText(&Record.Text.emrtext, (Tests[i].fOptions & ETO_PDY) ? 40 : 30, Tests[i].nChars, Tests[i].fOptions,
                 sizeof(Record.Text), Tests[i].cbDx ? sizeof(Record.Text) + 8 : 0);
        memcpy(Record.Data, String, Tests[i].Type == EMR_EXTTEXTOUTA ? 4 : 8);
        memcpy(Record.Data + 8, (Tests[i].fOptions & ETO_PDY) ? DxDy : Dx, Tests[i].cbDx);
        StartMetafile();
        if (!Tests[i].nChars)
            AddRecord(&Color, sizeof(Color));
        AddRecord(&Record, Record.Text.emr.nSize);
        EndMetafile(Tests[i].Name, Tests[i].Draw);
    }

    for (i = 0; i < 2; i++)
    {
        memset(&PolyRecord, 0, sizeof(PolyRecord));
        PolyRecord.Texts.emr.iType = i ? EMR_POLYTEXTOUTA : EMR_POLYTEXTOUTW;
        PolyRecord.Texts.emr.nSize = sizeof(PolyRecord);
        PolyRecord.Texts.iGraphicsMode = GM_ADVANCED;
        PolyRecord.Texts.exScale = PolyRecord.Texts.eyScale = 1.0f;
        PolyRecord.Texts.cStrings = 2;
        FillText(&PolyRecord.Texts.aemrtext[0], 10, 3, 0, sizeof(PolyRecord) - 20, sizeof(PolyRecord) - 12);
        FillText(&PolyRecord.Second, 50, 2, ETO_CLIPPED, sizeof(PolyRecord) - 20, sizeof(PolyRecord) - 12);
        memcpy(PolyRecord.Data, i ? (const void *)"abc" : (const void *)L"abc", i ? 4 : 8);
        memcpy(PolyRecord.Dx, Dx, sizeof(Dx));
        StartMetafile();
        AddRecord(&PolyRecord, sizeof(PolyRecord));
        EndMetafile(i ? "EMR_POLYTEXTOUTA" : "EMR_POLYTEXTOUTW", DrawTexts);
    }
}

static void DrawStretchDib(HDC hdc)
{
    StretchDIBits(hdc, 10, 20, 40, 40, 0, 0, DIB_CX, DIB_CY, Dib.Bits, (BITMAPINFO *)&Dib.bmih, DIB_RGB_COLORS, SRCCOPY);
}

static void DrawSetDib(HDC hdc)
{
    SetDIBitsToDevice(hdc, 10, 20, DIB_CX, DIB_CY, 0, 0, 0, DIB_CY, Dib.Bits, (BITMAPINFO *)&Dib.bmih, DIB_RGB_COLORS);
}

static HDC MakeSource(HDC hdc, HBITMAP *Bitmap)
{
    HDC hdcSrc = CreateCompatibleDC(NULL);

    *Bitmap = CreateDIBitmap(hdcDib, &Dib.bmih, CBM_INIT, Dib.Bits, (BITMAPINFO *)&Dib.bmih, DIB_RGB_COLORS);
    SelectObject(hdcSrc, *Bitmap);
    return hdcSrc;
}

static void DrawBlts(HDC hdc)
{
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, 128, 0 };
    HBITMAP hbm;
    HDC hdcSrc = MakeSource(hdc, &hbm);

    BitBlt(hdc, 5, 5, DIB_CX, DIB_CY, hdcSrc, 0, 0, SRCCOPY);
    StretchBlt(hdc, 20, 5, 3 * DIB_CX, 2 * DIB_CY, hdcSrc, 0, 0, DIB_CX, DIB_CY, SRCCOPY);
    GdiAlphaBlend(hdc, 50, 5, DIB_CX, DIB_CY, hdcSrc, 0, 0, DIB_CX, DIB_CY, Blend);
    DeleteDC(hdcSrc);
    DeleteObject(hbm);
}

/* An image of 8 bits with a table of palette indices: the table is larger than the image */
static struct
{
    BITMAPINFOHEADER bmih;
    WORD Colors[256];
    BYTE Bits[DIB_CX * DIB_CY];
} PalDib;

static void DrawStretchPalDib(HDC hdc)
{
    StretchDIBits(hdc, 10, 20, 40, 40, 0, 0, DIB_CX, DIB_CY, PalDib.Bits, (BITMAPINFO *)&PalDib.bmih, DIB_PAL_COLORS,
                  SRCCOPY);
}

static void DrawSetPalDib(HDC hdc)
{
    SetDIBitsToDevice(hdc, 10, 20, DIB_CX, DIB_CY, 0, 0, 0, DIB_CY, PalDib.Bits, (BITMAPINFO *)&PalDib.bmih,
                      DIB_PAL_COLORS);
}

static void TestPaletteImages(void)
{
    DWORD i;

    PalDib.bmih.biSize = sizeof(PalDib.bmih);
    PalDib.bmih.biWidth = DIB_CX;
    PalDib.bmih.biHeight = DIB_CY;
    PalDib.bmih.biPlanes = 1;
    PalDib.bmih.biBitCount = 8;
    PalDib.bmih.biSizeImage = sizeof(PalDib.Bits);
    PalDib.bmih.biClrUsed = ARRAYSIZE(PalDib.Colors);
    for (i = 0; i < ARRAYSIZE(PalDib.Colors); i++)
        PalDib.Colors[i] = i % 20;
    for (i = 0; i < ARRAYSIZE(PalDib.Bits); i++)
        PalDib.Bits[i] = i * 7;
    RecordCall("StretchDIBits, palette indices", DrawStretchPalDib);
    RecordCall("SetDIBitsToDevice, palette indices", DrawSetPalDib);
}

static void TestImages(void)
{
    DWORD i;

    Dib.bmih.biSize = sizeof(Dib.bmih);
    Dib.bmih.biWidth = DIB_CX;
    Dib.bmih.biHeight = DIB_CY;
    Dib.bmih.biPlanes = 1;
    Dib.bmih.biBitCount = 32;
    for (i = 0; i < ARRAYSIZE(Dib.Bits); i++)
        Dib.Bits[i] = RGB(i * 7, 200 - i * 5, i * 3);

    Dib.bmih.biSizeImage = sizeof(Dib.Bits);
    RecordCall("StretchDIBits", DrawStretchDib);
    RecordCall("SetDIBitsToDevice", DrawSetDib);
    RecordCall("BitBlt, StretchBlt, GdiAlphaBlend", DrawBlts);

    /* An uncompressed image does not need its size */
    Dib.bmih.biSizeImage = 0;
    RecordCall("StretchDIBits, no size", DrawStretchDib);
    RecordCall("SetDIBitsToDevice, no size", DrawSetDib);
}

static int CALLBACK FindText(HDC hdc, HANDLETABLE *pht, const ENHMETARECORD *pemr, int nHandles, LPARAM lParam)
{
    const EMREXTTEXTOUTW *Text = (const EMREXTTEXTOUTW *)pemr;

    if (pemr->iType != EMR_EXTTEXTOUTW)
        return 1;
    *(BOOL *)lParam = TRUE;
    ok_hex(Text->emrtext.fOptions & ETO_PDY, ETO_PDY);
    ok(Text->emr.nSize >= Text->emrtext.offDx + sizeof(DxDy), "the record has %lu bytes, the distances are at %lu\n",
       Text->emr.nSize, Text->emrtext.offDx);
    if (Text->emr.nSize >= Text->emrtext.offDx + sizeof(DxDy))
        ok(!memcmp((const BYTE *)Text + Text->emrtext.offDx, DxDy, sizeof(DxDy)), "the distances are different\n");
    return 0;
}

/* Each character has two distances */
static void TestRecordedText(void)
{
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    HENHMETAFILE hemf;
    BOOL Found = FALSE;

    DrawTextPdy(hdc);
    hemf = CloseEnhMetaFile(hdc);
    EnumEnhMetaFile(NULL, hemf, FindText, &Found, NULL);
    ok(Found, "no text was recorded\n");
    DeleteEnhMetaFile(hemf);
    RecordCall("ExtTextOutW", DrawText3);
    RecordCall("ExtTextOutW, ETO_PDY", DrawTextPdy);
}

START_TEST(EmfDrawRecords)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, 32, BI_RGB } };
    HBITMAP hbm, hbmOld;

    hdcDib = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdcDib, &bmi, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    hbmOld = SelectObject(hdcDib, hbm);
    /* The mode a metafile is played in */
    SetGraphicsMode(hdcDib, GM_ADVANCED);

    TestPoints();
    TestText();
    TestImages();
    TestPaletteImages();
    TestRecordedText();

    SelectObject(hdcDib, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcDib);
}
