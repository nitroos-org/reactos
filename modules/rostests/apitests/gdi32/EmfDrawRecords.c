/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Playing the 16-bit point records and the records with several texts of an enhanced metafile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The picture of a played record is compared with the picture of the same call on the bitmap itself.
 */

#include "precomp.h"

#define SIZE 100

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
static const RECT TextRect = { 5, 20, 70, 60 };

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
        { "polygon", 0, EMR_POLYGON16, 7, FALSE, FALSE, DrawPolygon },
        { "polyline", 0, EMR_POLYLINE16, 7, FALSE, FALSE, DrawPolyline },
        { "polyline to", 0, EMR_POLYLINETO16, 7, TRUE, FALSE, DrawPolylineTo },
        { "Bezier", 0, EMR_POLYBEZIER16, 7, FALSE, FALSE, DrawPolyBezier },
        { "Bezier to", 0, EMR_POLYBEZIERTO16, 6, TRUE, FALSE, DrawPolyBezierTo },
        { "polygons", 0, EMR_POLYPOLYGON16, 7, FALSE, TRUE, DrawPolyPolygon },
        { "polylines", 0, EMR_POLYPOLYLINE16, 7, FALSE, TRUE, DrawPolyPolyline },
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
    struct
    {
        EMRPOLYTEXTOUTW Texts;
        EMRTEXT Second;
        BYTE Data[8];
        INT Dx[3];
    } PolyRecord;
    DWORD i;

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

    SelectObject(hdcDib, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcDib);
}
