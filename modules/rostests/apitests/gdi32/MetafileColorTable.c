/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The color table of a DIB in the records of StretchDIBits and SetDIBitsToDevice
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 16
#define CY 2

/* This usage means that there is no color table */
#define DIB_PAL_INDICES 2

/* There is no such usage. StretchDIBits records nothing but the header */
#define DIB_NO_USAGE 3

/* The header is a BITMAPINFOHEADER, a BITMAPV4HEADER or a BITMAPV5HEADER, the color table is behind it */
static union
{
    BITMAPINFOHEADER bmih;
    BYTE Data[sizeof(BITMAPV5HEADER) + 256 * sizeof(RGBQUAD)];
} Dib;
static DWORD HeaderSize;
static BYTE Bits[CX * CY * 3];
static BYTE Metafile[16384];

/* The DIB that is drawn: the one above, or a copy of it that ends with the readable memory */
static const BITMAPINFO *DibInfo = (const BITMAPINFO *)&Dib;
static BYTE *EndOfMemory;

typedef struct
{
    WORD BitCount;
    WORD Used;      /* biClrUsed */
    WORD Table;     /* entries in the record */
} CASE;

static const CASE Cases[] =
{
    { 1, 0, 2 }, { 1, 1, 1 }, { 1, 2, 2 },
    { 4, 0, 16 }, { 4, 3, 3 }, { 4, 16, 16 },
    { 8, 0, 256 }, { 8, 3, 3 }, { 8, 256, 256 },
    { 24, 0, 0 },
};

static DWORD GetTableSize(const CASE *Case, UINT Usage)
{
    if (Usage >= DIB_PAL_INDICES)
        return 0;
    return Case->Table * (Usage == DIB_PAL_COLORS ? sizeof(WORD) : sizeof(RGBQUAD));
}

static DWORD FillDib(const CASE *Case, UINT Usage)
{
    DWORD Size = ((CX * Case->BitCount + 31) / 32) * 4 * CY;
    PVOID Colors = Dib.Data + HeaderSize;
    UINT i;

    ZeroMemory(&Dib, sizeof(Dib));
    Dib.bmih.biSize = HeaderSize;
    Dib.bmih.biWidth = CX;
    Dib.bmih.biHeight = CY;
    Dib.bmih.biPlanes = 1;
    Dib.bmih.biBitCount = Case->BitCount;
    Dib.bmih.biCompression = BI_RGB;
    Dib.bmih.biSizeImage = Size;
    Dib.bmih.biClrUsed = Case->Used;
    for (i = 0; i < Case->Table; i++)
    {
        if (Usage == DIB_PAL_COLORS)
            ((WORD *)Colors)[i] = (WORD)(i % 20);
        else
            ((DWORD *)Colors)[i] = RGB(255 - i, 100 + i / 2, i);
    }
    return Size;
}

static INT Draw(HDC hdc, BOOL Stretch, UINT Usage)
{
    if (Stretch)
        return StretchDIBits(hdc, 0, 0, CX, CY, 0, 0, CX, CY, Bits, DibInfo, Usage, SRCCOPY);
    return SetDIBitsToDevice(hdc, 0, 0, CX, CY, 0, 0, 0, CY, Bits, DibInfo, Usage);
}

/* Nothing behind the header and its color table can be read while this is drawn */
static VOID DrawAtEndOfMemory(HDC hdc, BOOL Stretch, UINT Usage, DWORD InfoSize)
{
    DibInfo = (const BITMAPINFO *)(EndOfMemory - InfoSize);
    CopyMemory(EndOfMemory - InfoSize, &Dib, InfoSize);
    Draw(hdc, Stretch, Usage);
    DibInfo = (const BITMAPINFO *)&Dib;
}

static void TestEnhanced(const CASE *Case, BOOL Stretch, UINT Usage)
{
    DWORD Size = FillDib(Case, Usage), Type = Stretch ? EMR_STRETCHDIBITS : EMR_SETDIBITSTODEVICE;
    DWORD InfoSize = HeaderSize + GetTableSize(Case, Usage);
    DWORD offBmi, cbBmi, offBits, cbBits, Total, Offset;
    const char *Name = Stretch ? "EMR_STRETCHDIBITS" : "EMR_SETDIBITSTODEVICE";
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    const EMR *Record = NULL;
    HENHMETAFILE hemf;

    DrawAtEndOfMemory(hdc, Stretch, Usage, InfoSize);
    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "%s, %u bits, %u used, usage %u: no metafile\n", Name, Case->BitCount, Case->Used, Usage);
    Total = GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile);
    DeleteEnhMetaFile(hemf);
    for (Offset = 0; Offset < Total; Offset += Record->nSize)
    {
        Record = (const EMR *)(Metafile + Offset);
        if (Record->iType == Type || Record->nSize < sizeof(EMR))
            break;
    }
    ok(Offset < Total && Record->iType == Type, "%s: no record for %u bits\n", Name, Case->BitCount);
    if (Offset >= Total || Record->iType != Type)
        return;

    if (Stretch)
    {
        const EMRSTRETCHDIBITS *Emr = (const EMRSTRETCHDIBITS *)Record;
        offBmi = Emr->offBmiSrc; cbBmi = Emr->cbBmiSrc; offBits = Emr->offBitsSrc; cbBits = Emr->cbBitsSrc;
    }
    else
    {
        const EMRSETDIBITSTODEVICE *Emr = (const EMRSETDIBITSTODEVICE *)Record;
        offBmi = Emr->offBmiSrc; cbBmi = Emr->cbBmiSrc; offBits = Emr->offBitsSrc; cbBits = Emr->cbBitsSrc;
    }
    ok(cbBmi == InfoSize, "%s, header %lu, %u bits, %u used, usage %u: header and table %lu bytes, expected %lu\n",
       Name, HeaderSize, Case->BitCount, Case->Used, Usage, cbBmi, InfoSize);
    ok(cbBits == Size, "%s, %u bits, %u used: %lu bytes of bits, expected %lu\n", Name, Case->BitCount, Case->Used, cbBits, Size);
    ok(Record->nSize % sizeof(DWORD) == 0 && offBits % sizeof(DWORD) == 0, "%s, %u bits, %u used, usage %u: bits at %lu in %lu bytes\n",
       Name, Case->BitCount, Case->Used, Usage, offBits, Record->nSize);
    ok(offBmi + cbBmi <= offBits && offBits + cbBits <= Record->nSize, "%s, %u bits, %u used: %lu + %lu, %lu + %lu in %lu bytes\n",
       Name, Case->BitCount, Case->Used, offBmi, cbBmi, offBits, cbBits, Record->nSize);
    if (cbBmi >= InfoSize && offBits + Size <= Record->nSize)
    {
        ok(!memcmp((const BYTE *)Record + offBmi, &Dib, InfoSize),
           "%s, %u bits, %u used, usage %u: wrong header or colors\n", Name, Case->BitCount, Case->Used, Usage);
        ok(!memcmp((const BYTE *)Record + offBits, Bits, Size), "%s, %u bits, %u used: wrong bits\n", Name, Case->BitCount,
           Case->Used);
    }
}

static void TestWindows(const CASE *Case, BOOL Stretch, UINT Usage)
{
    DWORD Size = FillDib(Case, Usage), Expected, Total, Offset;
    DWORD InfoSize = HeaderSize + GetTableSize(Case, Usage);
    WORD Function = Stretch ? META_STRETCHDIB : META_SETDIBTODEV, Parameters = Stretch ? 11 : 9;
    const char *Name = Stretch ? "META_STRETCHDIB" : "META_SETDIBTODEV";
    HDC hdc = CreateMetaFileW(NULL);
    const METARECORD *Record = NULL;
    const BYTE *Info;
    HMETAFILE hmf;

    DrawAtEndOfMemory(hdc, Stretch, Usage, InfoSize);
    hmf = CloseMetaFile(hdc);
    Total = GetMetaFileBitsEx(hmf, sizeof(Metafile), Metafile);
    DeleteMetaFile(hmf);
    for (Offset = sizeof(METAHEADER); Offset < Total; Offset += Record->rdSize * sizeof(WORD))
    {
        Record = (const METARECORD *)(Metafile + Offset);
        if (Record->rdFunction == Function || Record->rdSize < 3)
            break;
    }
    ok(Offset < Total && Record->rdFunction == Function, "%s: no record for %u bits\n", Name, Case->BitCount);
    if (Offset >= Total || Record->rdFunction != Function)
        return;

    Expected = FIELD_OFFSET(METARECORD, rdParm) + Parameters * sizeof(WORD) + InfoSize + Size;
    ok(Record->rdSize * sizeof(WORD) == Expected, "%s, header %lu, %u bits, %u used, usage %u: %lu bytes, expected %lu\n", Name,
       HeaderSize, Case->BitCount, Case->Used, Usage, Record->rdSize * sizeof(WORD), Expected);
    if (Record->rdSize * sizeof(WORD) >= Expected)
    {
        Info = (const BYTE *)&Record->rdParm[Parameters];
        ok(!memcmp(Info, &Dib, InfoSize), "%s, %u bits, %u used, usage %u: wrong header or colors\n", Name,
           Case->BitCount, Case->Used, Usage);
        ok(!memcmp(Info + InfoSize, Bits, Size), "%s, %u bits, %u used: wrong bits\n", Name,
           Case->BitCount, Case->Used);
    }
}

/* The size of run length data is not a number of whole DWORDs */
static void TestRunLength(BOOL Stretch)
{
    static const BYTE Data[] = { 8, 1, 8, 2, 0, 0, 16, 3, 0, 1 };
    static const CASE Case = { 8, 4, 4 };
    DWORD Total, Offset, Type = Stretch ? EMR_STRETCHDIBITS : EMR_SETDIBITSTODEVICE;
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    const EMR *Record = NULL;
    HENHMETAFILE hemf;

    FillDib(&Case, DIB_RGB_COLORS);
    Dib.bmih.biCompression = BI_RLE8;
    Dib.bmih.biSizeImage = sizeof(Data);
    memcpy(Bits, Data, sizeof(Data));
    Draw(hdc, Stretch, DIB_RGB_COLORS);
    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "Run length data, record type %lu: no metafile\n", Type);
    Total = GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile);
    DeleteEnhMetaFile(hemf);
    for (Offset = 0; Offset < Total; Offset += Record->nSize)
    {
        Record = (const EMR *)(Metafile + Offset);
        if (Record->iType == Type || Record->nSize < sizeof(EMR))
            break;
    }
    ok(Offset < Total && Record->iType == Type, "Run length data: no record of type %lu\n", Type);
    if (Offset >= Total || Record->iType != Type)
        return;
    ok(Record->nSize % sizeof(DWORD) == 0, "Record type %lu: %lu bytes\n", Type, Record->nSize);
    if (Stretch)
        ok(((const EMRSTRETCHDIBITS *)Record)->cbBitsSrc == sizeof(Data), "%lu bytes of run length data\n",
           ((const EMRSTRETCHDIBITS *)Record)->cbBitsSrc);
    else
        ok(((const EMRSETDIBITSTODEVICE *)Record)->cbBitsSrc == sizeof(Data), "%lu bytes of run length data\n",
           ((const EMRSETDIBITSTODEVICE *)Record)->cbBitsSrc);
}

/* The picture of the played metafile is the picture of the call itself */
static void TestPlayed(const CASE *Case, BOOL Stretch, BOOL Enhanced, HDC hdcDib, const DWORD *Pixels)
{
    static DWORD Direct[CX * CY];
    UINT i, Different = 0;
    INT Lines;

    FillDib(Case, DIB_RGB_COLORS);
    PatBlt(hdcDib, 0, 0, CX, CY, WHITENESS);
    Lines = Draw(hdcDib, Stretch, DIB_RGB_COLORS);
    ok(Lines == CY, "%s, %u bits, %u used: %d lines\n", Stretch ? "StretchDIBits" : "SetDIBitsToDevice", Case->BitCount, Case->Used,
       Lines);
    GdiFlush();
    memcpy(Direct, Pixels, sizeof(Direct));
    PatBlt(hdcDib, 0, 0, CX, CY, WHITENESS);

    if (Enhanced)
    {
        HDC hdc = CreateEnhMetaFileW(hdcDib, NULL, NULL, NULL);
        HENHMETAFILE hemf;
        ENHMETAHEADER Header;
        RECT rc;

        Draw(hdc, Stretch, DIB_RGB_COLORS);
        hemf = CloseEnhMetaFile(hdc);
        GetEnhMetaFileHeader(hemf, sizeof(Header), &Header);
        rc.left = MulDiv(Header.rclFrame.left, Header.szlDevice.cx, Header.szlMillimeters.cx * 100);
        rc.top = MulDiv(Header.rclFrame.top, Header.szlDevice.cy, Header.szlMillimeters.cy * 100);
        rc.right = MulDiv(Header.rclFrame.right, Header.szlDevice.cx, Header.szlMillimeters.cx * 100);
        rc.bottom = MulDiv(Header.rclFrame.bottom, Header.szlDevice.cy, Header.szlMillimeters.cy * 100);
        ok(PlayEnhMetaFile(hdcDib, hemf, &rc), "PlayEnhMetaFile failed\n");
        DeleteEnhMetaFile(hemf);
    }
    else
    {
        HDC hdc = CreateMetaFileW(NULL);
        HMETAFILE hmf;

        Draw(hdc, Stretch, DIB_RGB_COLORS);
        hmf = CloseMetaFile(hdc);
        ok(PlayMetaFile(hdcDib, hmf), "PlayMetaFile failed\n");
        DeleteMetaFile(hmf);
    }
    GdiFlush();
    for (i = 0; i < CX * CY; i++)
        Different += ((Direct[i] ^ Pixels[i]) & 0xFFFFFF) != 0;
    ok(Different == 0, "%s, %s, header %lu, %u bits, %u used: %u pixels differ\n", Enhanced ? "Enhanced" : "Windows",
       Stretch ? "StretchDIBits" : "SetDIBitsToDevice", HeaderSize, Case->BitCount, Case->Used, Different);
}

/* An enhanced metafile with the picture is played into another one, which has the picture too: the record is accepted.
 * With Enhanced == FALSE the first one is a Windows metafile */
static void TestReplay(const CASE *Case, BOOL Stretch, BOOL Enhanced)
{
    const char *Name = Enhanced ? "Enhanced" : "Windows";
    DWORD Size = FillDib(Case, DIB_PAL_INDICES), Type = Stretch ? EMR_STRETCHDIBITS : EMR_SETDIBITSTODEVICE;
    HDC hdc = Enhanced ? CreateEnhMetaFileW(NULL, NULL, NULL, NULL) : CreateMetaFileW(NULL);
    HDC hdcSecond = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    const EMR *Record = NULL;
    HENHMETAFILE hemf;
    HMETAFILE hmf;
    DWORD Total, Offset;
    RECT rc = { 0, 0, 100, 100 };

    Draw(hdc, Stretch, DIB_PAL_INDICES);
    if (Enhanced)
    {
        hemf = CloseEnhMetaFile(hdc);
        PlayEnhMetaFile(hdcSecond, hemf, &rc);
        DeleteEnhMetaFile(hemf);
    }
    else
    {
        hmf = CloseMetaFile(hdc);
        PlayMetaFile(hdcSecond, hmf);
        DeleteMetaFile(hmf);
    }
    hemf = CloseEnhMetaFile(hdcSecond);
    Total = GetEnhMetaFileBits(hemf, sizeof(Metafile), Metafile);
    DeleteEnhMetaFile(hemf);
    for (Offset = 0; Offset < Total; Offset += Record->nSize)
    {
        Record = (const EMR *)(Metafile + Offset);
        if (Record->iType == Type || Record->nSize < sizeof(EMR))
            break;
    }
    ok(Offset < Total && Record->iType == Type, "%s, type %lu, header %lu, %u bits, %u used: the picture is not played\n", Name,
       Type, HeaderSize, Case->BitCount, Case->Used);
    if (Offset < Total && Record->iType == Type)
    {
        DWORD offBits = Stretch ? ((const EMRSTRETCHDIBITS *)Record)->offBitsSrc : ((const EMRSETDIBITSTODEVICE *)Record)->offBitsSrc;

        ok(offBits + Size <= Record->nSize && !memcmp((const BYTE *)Record + offBits, Bits, Size),
           "%s, type %lu, header %lu, %u bits, %u used: wrong bits\n", Name, Type, HeaderSize, Case->BitCount, Case->Used);
    }
}

/* Without a color table nothing behind the header is needed: the header, or the packed DIB, ends with the memory */
static void TestEndOfMemory(const CASE *Case)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    DWORD Size = FillDib(Case, DIB_PAL_INDICES), OldProtect;
    INT Lines, Expected;
    SYSTEM_INFO Info;
    HBITMAP hbm, hbmOld;
    HBRUSH hbr;
    PVOID Pixels;
    BYTE *Memory, *End;
    UINT Stretch;
    HDC hdc;

    GetSystemInfo(&Info);
    Memory = VirtualAlloc(NULL, 2 * Info.dwPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    hdc = CreateCompatibleDC(NULL);
    bmi.bmiHeader.biBitCount = Case->BitCount;
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &Pixels, NULL, 0);
    ok(Memory != NULL && hbm != NULL, "no memory\n");
    if (!Memory || !hbm)
        return;
    hbmOld = SelectObject(hdc, hbm);
    End = Memory + Info.dwPageSize;
    VirtualProtect(End, Info.dwPageSize, PAGE_NOACCESS, &OldProtect);

    CopyMemory(End - HeaderSize, &Dib, HeaderSize);
    for (Stretch = 0; Stretch < 2; Stretch++)
    {
        Expected = Draw(hdc, Stretch, DIB_PAL_INDICES);
        if (Stretch)
            Lines = StretchDIBits(hdc, 0, 0, CX, CY, 0, 0, CX, CY, Bits, (BITMAPINFO *)(End - HeaderSize), DIB_PAL_INDICES, SRCCOPY);
        else
            Lines = SetDIBitsToDevice(hdc, 0, 0, CX, CY, 0, 0, 0, CY, Bits, (BITMAPINFO *)(End - HeaderSize), DIB_PAL_INDICES);
        ok(Expected == CY && Lines == Expected, "%s, header %lu, %u bits, %u used: %d lines at the end of the memory, else %d\n",
           Stretch ? "StretchDIBits" : "SetDIBitsToDevice", HeaderSize, Case->BitCount, Case->Used, Lines, Expected);
    }

    CopyMemory(End - Size - HeaderSize, &Dib, HeaderSize);
    CopyMemory(End - Size, Bits, Size);
    hbr = CreateDIBPatternBrushPt(End - Size - HeaderSize, DIB_PAL_INDICES);
    ok(hbr != NULL, "CreateDIBPatternBrushPt, header %lu, %u bits, %u used: no brush at the end of the memory\n", HeaderSize,
       Case->BitCount, Case->Used);
    DeleteObject(hbr);

    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    VirtualFree(Memory, 0, MEM_RELEASE);
}

START_TEST(MetafileColorTable)
{
    static const DWORD HeaderSizes[] = { sizeof(BITMAPINFOHEADER), sizeof(BITMAPV4HEADER), sizeof(BITMAPV5HEADER) };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    HDC hdcDib = CreateCompatibleDC(NULL);
    HGDIOBJ hbmOld;
    HBITMAP hbm;
    DWORD *Pixels, OldProtect;
    UINT i, j, Usage;
    SYSTEM_INFO Info;

    GetSystemInfo(&Info);
    EndOfMemory = VirtualAlloc(NULL, 2 * Info.dwPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    ok(EndOfMemory != NULL, "no memory\n");
    if (!EndOfMemory)
        return;
    EndOfMemory += Info.dwPageSize;
    VirtualProtect(EndOfMemory, Info.dwPageSize, PAGE_NOACCESS, &OldProtect);

    hbm = CreateDIBSection(hdcDib, &bmi, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    ok(hbm != NULL, "CreateDIBSection failed\n");
    if (!hbm)
        return;
    hbmOld = SelectObject(hdcDib, hbm);

    for (i = 0; i < _countof(Cases); i++)
    {
        /* Pixels inside of the smallest table of the depth */
        for (j = 0; j < sizeof(Bits); j++)
        {
            if (Cases[i].BitCount == 1)
                Bits[j] = Cases[i].Table < 2 ? 0 : 0x5A;
            else if (Cases[i].BitCount == 4)
                Bits[j] = (BYTE)((j % Cases[i].Table) << 4 | (j * 5 + 1) % Cases[i].Table);
            else if (Cases[i].BitCount == 8)
                Bits[j] = (BYTE)(j * 7 % Cases[i].Table);
            else
                Bits[j] = (BYTE)(j * 7);
        }
        for (j = 0; j < 2 * _countof(HeaderSizes); j++)
        {
            HeaderSize = HeaderSizes[j / 2];
            for (Usage = DIB_RGB_COLORS; Usage <= DIB_NO_USAGE; Usage++)
            {
                /* SetDIBitsToDevice refuses a usage that does not exist */
                if (Usage == DIB_NO_USAGE && !(j % 2))
                    continue;
                TestEnhanced(&Cases[i], j % 2, Usage);
                TestWindows(&Cases[i], j % 2, Usage);
            }
            TestPlayed(&Cases[i], j % 2, TRUE, hdcDib, Pixels);
            TestPlayed(&Cases[i], j % 2, FALSE, hdcDib, Pixels);
            TestReplay(&Cases[i], j % 2, TRUE);
            TestReplay(&Cases[i], j % 2, FALSE);
            if (j % 2)
                TestEndOfMemory(&Cases[i]);
        }
    }
    HeaderSize = sizeof(BITMAPINFOHEADER);
    TestRunLength(FALSE);
    TestRunLength(TRUE);
    SelectObject(hdcDib, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcDib);
}
