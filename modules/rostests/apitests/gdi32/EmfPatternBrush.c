/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Recording and playing pattern brushes in enhanced and in old metafiles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The picture of a played metafile is compared with the picture of the same drawing on the bitmap itself.
 */

#include "precomp.h"

#define SIZE 64
#define BRUSH_CX 12
#define BRUSH_CY 10

static DWORD *Pixels, Played[SIZE * SIZE];
static HDC hdcDib;

static struct
{
    BITMAPINFOHEADER bmih;
    BYTE Data[256 * sizeof(RGBQUAD) + BRUSH_CX * BRUSH_CY * sizeof(DWORD)];
} Dib;

static void Draw(HDC hdc, HBRUSH hbr)
{
    HGDIOBJ hbrOld = SelectObject(hdc, hbr);
    HGDIOBJ hpenOld = SelectObject(hdc, GetStockObject(NULL_PEN));

    ok(hbrOld != NULL, "The brush was not selected\n");
    Rectangle(hdc, 5, 7, 56, 53);
    SelectObject(hdc, hpenOld);
    SelectObject(hdc, hbrOld);
}

static void Compare(const char *Name, const char *Kind, HBRUSH hbr)
{
    UINT i, Painted = 0, Different = 0;

    GdiFlush();
    memcpy(Played, Pixels, sizeof(Played));
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    Draw(hdcDib, hbr);
    GdiFlush();
    for (i = 0; i < SIZE * SIZE; i++)
    {
        Painted += (Pixels[i] & 0xFFFFFF) != 0xFFFFFF;
        Different += ((Pixels[i] ^ Played[i]) & 0xFFFFFF) != 0;
    }
    ok(Painted != 0, "%s, %s: nothing was painted\n", Name, Kind);
    ok(Different == 0, "%s, %s: %u of %u pixels are different\n", Name, Kind, Different, Painted);
}

static void TestBrush(const char *Name, HBRUSH hbr)
{
    ENHMETAHEADER Header;
    HENHMETAFILE hemf;
    HMETAFILE hmf;
    RECT rc;
    HDC hdc;

    ok(hbr != NULL, "%s: no brush\n", Name);
    if (!hbr)
        return;

    /* The frame is the whole device: played to a rectangle of that size a unit is one pixel */
    hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    SetRect(&rc, 0, 0, GetDeviceCaps(hdc, HORZSIZE) * 100, GetDeviceCaps(hdc, VERTSIZE) * 100);
    DeleteEnhMetaFile(CloseEnhMetaFile(hdc));
    hdc = CreateEnhMetaFileW(NULL, NULL, &rc, NULL);
    ok(hdc != NULL, "%s: CreateEnhMetaFileW failed\n", Name);
    Draw(hdc, hbr);
    hemf = CloseEnhMetaFile(hdc);
    ok(GetEnhMetaFileHeader(hemf, sizeof(Header), &Header) != 0, "%s: GetEnhMetaFileHeader failed\n", Name);
    SetRect(&rc, 0, 0, Header.szlDevice.cx, Header.szlDevice.cy);
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    ok(PlayEnhMetaFile(hdcDib, hemf, &rc), "%s: PlayEnhMetaFile failed\n", Name);
    DeleteEnhMetaFile(hemf);
    Compare(Name, "enhanced metafile", hbr);

    hdc = CreateMetaFileW(NULL);
    ok(hdc != NULL, "%s: CreateMetaFileW failed\n", Name);
    Draw(hdc, hbr);
    hmf = CloseMetaFile(hdc);
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    ok(PlayMetaFile(hdcDib, hmf), "%s: PlayMetaFile failed\n", Name);
    DeleteMetaFile(hmf);
    Compare(Name, "old metafile", hbr);

    DeleteObject(hbr);
}

/* The record of a mono bitmap says then that the 32 bytes of its lines have more planes or bits: they are the lines of
 * such a bitmap, as CreateBitmap takes them */
static void TestMonoRecord(const char *Name, WORD Planes, WORD BitCount)
{
    static const WORD Pattern[] = { 0x11, 0x22, 0x44, 0x88, 0x0F, 0xF0, 0x55, 0xAA };
    static DWORD Metafile[1024];
    const UINT cy = 32 * 8 / (8 * Planes * BitCount);
    ENHMETAHEADER *Header = (ENHMETAHEADER *)Metafile;
    EMRCREATEMONOBRUSH *Record = NULL;
    BITMAPINFOHEADER *Info;
    BYTE *Bits = NULL;
    HENHMETAFILE hemf;
    HBITMAP hbm;
    HBRUSH hbr;
    DWORD Size, Offset, i;
    RECT rc;
    HDC hdc;

    hbm = CreateBitmap(8, 8, 1, 1, Pattern);
    hbr = CreatePatternBrush(hbm);
    DeleteObject(hbm);
    hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    Draw(hdc, hbr);
    hemf = CloseEnhMetaFile(hdc);
    DeleteObject(hbr);
    Size = GetEnhMetaFileBits(hemf, sizeof(Metafile), (BYTE *)Metafile);
    DeleteEnhMetaFile(hemf);

    for (Offset = 0; Offset + sizeof(EMR) <= Size; Offset += ((EMR *)((BYTE *)Metafile + Offset))->nSize)
    {
        Record = (EMRCREATEMONOBRUSH *)((BYTE *)Metafile + Offset);
        if (Record->emr.iType == EMR_CREATEMONOBRUSH || Record->emr.nSize == 0)
            break;
    }
    ok(Record && Record->emr.iType == EMR_CREATEMONOBRUSH && Record->cbBits == 32, "%s: no record\n", Name);
    if (!Record || Record->emr.iType != EMR_CREATEMONOBRUSH || Record->cbBits != 32)
        return;

    /* The frame is the whole device: played to a rectangle of that size a unit is one pixel */
    SetRect((RECT *)&Header->rclFrame, 0, 0, Header->szlMillimeters.cx * 100, Header->szlMillimeters.cy * 100);
    Info = (BITMAPINFOHEADER *)((BYTE *)Record + Record->offBmi);
    Info->biWidth = 8;
    Info->biHeight = cy;
    Info->biPlanes = Planes;
    Info->biBitCount = BitCount;
    Info->biClrUsed = 1;
    Record->iUsage = 2; /* A mono bitmap without colors, no name in the headers */
    Bits = (BYTE *)Record + Record->offBits;
    for (i = 0; i < 32; i++)
        Bits[i] = i * 37 + 5;

    hemf = SetEnhMetaFileBits(Size, (BYTE *)Metafile);
    SetRect(&rc, 0, 0, Header->szlDevice.cx, Header->szlDevice.cy);
    PatBlt(hdcDib, 0, 0, SIZE, SIZE, WHITENESS);
    ok(PlayEnhMetaFile(hdcDib, hemf, &rc), "%s: PlayEnhMetaFile failed\n", Name);
    DeleteEnhMetaFile(hemf);

    hbm = CreateBitmap(8, cy, Planes, BitCount, Bits);
    hbr = CreatePatternBrush(hbm);
    ok(hbr != NULL, "%s: no brush\n", Name);
    Compare(Name, "enhanced metafile", hbr);
    DeleteObject(hbr);
    DeleteObject(hbm);
}

static HBRUSH CreateDibBrush(UINT cBits, LONG Height, UINT Usage)
{
    UINT i, cColors = cBits <= 8 ? 1 << cBits : 0;
    UINT cjLine = ((BRUSH_CX * cBits + 31) & ~31) / 8;
    BYTE *Bits = Dib.Data;

    memset(&Dib, 0, sizeof(Dib));
    Dib.bmih.biSize = sizeof(Dib.bmih);
    Dib.bmih.biWidth = BRUSH_CX;
    Dib.bmih.biHeight = Height;
    Dib.bmih.biPlanes = 1;
    Dib.bmih.biBitCount = cBits;
    Dib.bmih.biCompression = BI_RGB;
    if (Usage == DIB_PAL_COLORS)
    {
        /* Indices into the palette of the DC, which has 20 colors */
        for (i = 0; i < cColors; i++, Bits += sizeof(WORD))
            *(WORD *)Bits = (cColors - i) % 20;
    }
    else
    {
        /* None of these colors is in the default palette */
        for (i = 0; i < cColors; i++, Bits += sizeof(RGBQUAD))
            *(DWORD *)Bits = 0x10203A + i * 0x030507 % 0xD0D0D0;
    }

    for (i = 0; i < cjLine * BRUSH_CY; i++)
        Bits[i] = i * 37 + i / 7;
    return CreateDIBPatternBrushPt(&Dib, Usage);
}

static void TestDibBrushes(void)
{
    static const WORD BitCounts[] = { 1, 4, 8, 16, 24, 32 };
    static const DWORD Masks[] = { 0xF800, 0x07E0, 0x001F };
    char Name[64];
    UINT i;

    for (i = 0; i < _countof(BitCounts); i++)
    {
        sprintf(Name, "DIB brush, %u bits", BitCounts[i]);
        TestBrush(Name, CreateDibBrush(BitCounts[i], BRUSH_CY, DIB_RGB_COLORS));
        sprintf(Name, "DIB brush, %u bits, from top to bottom", BitCounts[i]);
        TestBrush(Name, CreateDibBrush(BitCounts[i], -BRUSH_CY, DIB_RGB_COLORS));
    }

    /* The same pixels behind masks that give green 6 bits */
    DeleteObject(CreateDibBrush(16, BRUSH_CY, DIB_RGB_COLORS));
    Dib.bmih.biCompression = BI_BITFIELDS;
    memmove(Dib.Data + sizeof(Masks), Dib.Data, BRUSH_CX * BRUSH_CY * sizeof(WORD));
    memcpy(Dib.Data, Masks, sizeof(Masks));
    TestBrush("DIB brush, 16 bits, masks", CreateDIBPatternBrushPt(&Dib, DIB_RGB_COLORS));

    TestBrush("DIB brush, 4 bits, palette", CreateDibBrush(4, BRUSH_CY, DIB_PAL_COLORS));
    TestBrush("DIB brush, 8 bits, palette", CreateDibBrush(8, BRUSH_CY, DIB_PAL_COLORS));
}

static void TestBitmapBrushes(void)
{
    static const WORD Pattern[] = { 0x11, 0x22, 0x44, 0x88, 0x0F, 0xF0, 0x55, 0xAA };
    HBITMAP hbm;
    HDC hdcScreen;

    hbm = CreateBitmap(8, 8, 1, 1, Pattern);
    TestBrush("mono bitmap brush", CreatePatternBrush(hbm));
    DeleteObject(hbm);

    /* A bitmap with the colors of the screen, from the last DIB */
    DeleteObject(CreateDibBrush(24, BRUSH_CY, DIB_RGB_COLORS));
    hdcScreen = GetDC(NULL);
    hbm = CreateDIBitmap(hdcScreen, &Dib.bmih, CBM_INIT, Dib.Data, (BITMAPINFO *)&Dib, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdcScreen);
    TestBrush("color bitmap brush", CreatePatternBrush(hbm));
    DeleteObject(hbm);
}

START_TEST(EmfPatternBrush)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, 32, BI_RGB } };
    HBITMAP hbm;
    HGDIOBJ hbmOld;

    hdcDib = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(hdcDib, &bmi, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (!hbm)
        return;
    hbmOld = SelectObject(hdcDib, hbm);

    TestBitmapBrushes();
    TestDibBrushes();
    TestMonoRecord("mono record, 4 bits", 1, 4);
    TestMonoRecord("mono record, 4 planes", 4, 1);
    TestMonoRecord("mono record, 32 bits", 1, 32);

    SelectObject(hdcDib, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcDib);
}
