/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Alpha blends of very wide and very high bitmaps, scaled and not, for every format of the destination
 */

#include "precomp.h"

static const COLORREF gacr[8] =
{
    RGB(0, 0, 0), RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255),
    RGB(255, 255, 0), RGB(255, 0, 255), RGB(0, 255, 255), RGB(255, 255, 255)
};

/* The colour of a source pixel: it changes with every pixel, and in another way every 1000 pixels */
static COLORREF SourceColor(LONG l)
{
    return gacr[(l + l / 1000) % 8];
}

static HBITMAP CreateDib(LONG cx, LONG cy, WORD cBits, BOOL b565, PVOID *ppv)
{
    struct { BITMAPINFOHEADER h; DWORD adw[256]; } bmi;
    ULONG i;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.h.biSize = sizeof(bmi.h);
    bmi.h.biWidth = cx;
    bmi.h.biHeight = -cy;
    bmi.h.biPlanes = 1;
    bmi.h.biBitCount = cBits;
    bmi.h.biCompression = BI_RGB;
    if (b565)
    {
        bmi.h.biCompression = BI_BITFIELDS;
        bmi.adw[0] = 0xF800;
        bmi.adw[1] = 0x07E0;
        bmi.adw[2] = 0x001F;
    }
    else if (cBits <= 8)
    {
        bmi.h.biClrUsed = 8;
        for (i = 0; i < 8; i++)
            bmi.adw[i] = RGB(GetBValue(gacr[i]), GetGValue(gacr[i]), GetRValue(gacr[i]));
    }
    return CreateDIBSection(NULL, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, ppv, NULL, 0);
}

/* A line of cPixels source pixels, along x or along y */
static HBITMAP CreateSource(LONG cPixels, BOOL bHigh)
{
    PVOID pv;
    HBITMAP hbm = CreateDib(bHigh ? 1 : cPixels, bHigh ? cPixels : 1, 32, FALSE, &pv);
    LONG i;

    if (hbm != NULL)
    {
        for (i = 0; i < cPixels; i++)
        {
            COLORREF cr = SourceColor(i);
            ((DWORD *)pv)[i] = 0xFF000000 | RGB(GetBValue(cr), GetGValue(cr), GetRValue(cr));
        }
    }
    return hbm;
}

/* Compares the pixels at both ends and some between with the source pixels that belong there */
static void CheckLine(const char *pszWhat, HDC hdc, LONG cSource, LONG cDest, BOOL bHigh)
{
    LONG i, cBad = 0, lFirst = -1;
    COLORREF cr, crFirst = 0;

    for (i = 0; i < cDest; i += (i < 16 || i >= cDest - 16) ? 1 : min(37, cDest - 16 - i))
    {
        cr = GetPixel(hdc, bHigh ? 0 : i, bHigh ? i : 0);
        if (cr != SourceColor((LONG)((LONGLONG)i * cSource / cDest)))
        {
            if (cBad++ == 0)
            {
                lFirst = i;
                crFirst = cr;
            }
        }
    }
    ok(cBad == 0, "%s: %ld pixels are wrong, the first is %ld with 0x%06lx\n", pszWhat, cBad, lFirst, crFirst);
}

static void Test_Line(LONG cSource, LONG cDest, BOOL bHigh, WORD cBits, BOOL b565, BYTE AlphaFormat)
{
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AlphaFormat };
    HDC hdcSource = CreateCompatibleDC(NULL), hdcDest = CreateCompatibleDC(NULL);
    HBITMAP hbmSource = CreateSource(cSource, bHigh), hbmDest;
    HGDIOBJ hOldSource, hOldDest;
    char szWhat[100];
    PVOID pv;
    BOOL ret;

    hbmDest = CreateDib(bHigh ? 1 : cDest, bHigh ? cDest : 1, cBits, b565, &pv);
    sprintf(szWhat, "%ld to %ld %s, %u bpp%s, format %u", cSource, cDest, bHigh ? "high" : "wide", cBits, b565 ? " 565" : "", AlphaFormat);
    ok(hbmSource != NULL && hbmDest != NULL, "%s: no bitmaps\n", szWhat);
    if (hbmSource != NULL && hbmDest != NULL)
    {
        hOldSource = SelectObject(hdcSource, hbmSource);
        hOldDest = SelectObject(hdcDest, hbmDest);
        ret = GdiAlphaBlend(hdcDest, 0, 0, bHigh ? 1 : cDest, bHigh ? cDest : 1,
                            hdcSource, 0, 0, bHigh ? 1 : cSource, bHigh ? cSource : 1, bf);
        ok(ret == TRUE, "%s: the blend failed\n", szWhat);
        CheckLine(szWhat, hdcDest, cSource, cDest, bHigh);
        SelectObject(hdcSource, hOldSource);
        SelectObject(hdcDest, hOldDest);
    }
    DeleteObject(hbmSource);
    DeleteObject(hbmDest);
    DeleteDC(hdcSource);
    DeleteDC(hdcDest);
}

/* The same with a clip region of two pieces, one at each end */
static void Test_Clipped(LONG cPixels)
{
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, 0 };
    HDC hdcSource = CreateCompatibleDC(NULL), hdcDest = CreateCompatibleDC(NULL);
    HBITMAP hbmSource = CreateSource(cPixels, FALSE), hbmDest;
    HGDIOBJ hOldSource, hOldDest;
    HRGN hrgn = CreateRectRgn(0, 0, 100, 1), hrgn2 = CreateRectRgn(cPixels - 100, 0, cPixels, 1);
    PVOID pv;
    LONG i, cBad = 0;
    BOOL ret;

    CombineRgn(hrgn, hrgn, hrgn2, RGN_OR);
    hbmDest = CreateDib(cPixels, 1, 32, FALSE, &pv);
    ok(hbmSource != NULL && hbmDest != NULL, "no bitmaps\n");
    if (hbmSource != NULL && hbmDest != NULL)
    {
        hOldSource = SelectObject(hdcSource, hbmSource);
        hOldDest = SelectObject(hdcDest, hbmDest);
        PatBlt(hdcDest, 0, 0, cPixels, 1, WHITENESS);
        SelectClipRgn(hdcDest, hrgn);
        ret = GdiAlphaBlend(hdcDest, 0, 0, cPixels, 1, hdcSource, 0, 0, cPixels, 1, bf);
        ok(ret == TRUE, "the clipped blend failed\n");
        SelectClipRgn(hdcDest, NULL);
        for (i = 0; i < 100; i++)
        {
            cBad += (GetPixel(hdcDest, i, 0) != SourceColor(i));
            cBad += (GetPixel(hdcDest, cPixels - 1 - i, 0) != SourceColor(cPixels - 1 - i));
        }
        ok(cBad == 0, "%ld pixels in the clip are wrong\n", cBad);
        ok(GetPixel(hdcDest, 100, 0) == RGB(255, 255, 255), "drawn at the right of the first piece\n");
        ok(GetPixel(hdcDest, cPixels - 101, 0) == RGB(255, 255, 255), "drawn at the left of the second piece\n");
        SelectObject(hdcSource, hOldSource);
        SelectObject(hdcDest, hOldDest);
    }
    DeleteObject(hrgn);
    DeleteObject(hrgn2);
    DeleteObject(hbmSource);
    DeleteObject(hbmDest);
    DeleteDC(hdcSource);
    DeleteDC(hdcDest);
}

/* An icon with an alpha channel is blended as well */
static void Test_Icon(LONG cPixels)
{
    HDC hdcDest = CreateCompatibleDC(NULL);
    HBITMAP hbmDest;
    HGDIOBJ hOldDest;
    ICONINFO ii = { TRUE };
    HICON hIcon;
    PVOID pv;
    BOOL ret;

    ii.hbmColor = CreateSource(cPixels, FALSE);
    ii.hbmMask = CreateBitmap(cPixels, 1, 1, 1, NULL);
    hOldDest = SelectObject(hdcDest, ii.hbmMask);
    PatBlt(hdcDest, 0, 0, cPixels, 1, BLACKNESS);
    SelectObject(hdcDest, hOldDest);
    hIcon = CreateIconIndirect(&ii);
    hbmDest = CreateDib(cPixels, 1, 32, FALSE, &pv);
    ok(hIcon != NULL && hbmDest != NULL, "no icon or no bitmap\n");
    if (hIcon != NULL && hbmDest != NULL)
    {
        hOldDest = SelectObject(hdcDest, hbmDest);
        ret = DrawIconEx(hdcDest, 0, 0, hIcon, cPixels, 1, 0, NULL, DI_NORMAL);
        ok(ret == TRUE, "DrawIconEx failed\n");
        CheckLine("icon", hdcDest, cPixels, cPixels, FALSE);
        SelectObject(hdcDest, hOldDest);
    }
    DestroyIcon(hIcon);
    DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    DeleteObject(hbmDest);
    DeleteDC(hdcDest);
}

START_TEST(AlphaBlendWide)
{
    static const struct { LONG cSource, cDest; } aSizes[] =
    {
        { 7, 7 }, { 3, 11 }, { 11, 3 }, { 50000, 50000 }, { 40000, 60000 }, { 60000, 50000 }, { 1, 50000 }, { 50000, 7 }
    };
    static const struct { WORD cBits; BOOL b565; } aFormats[] =
    {
        { 32, FALSE }, { 24, FALSE }, { 16, TRUE }, { 16, FALSE }, { 8, FALSE }, { 4, FALSE }
    };
    ULONG i, j;

    for (i = 0; i < _countof(aSizes); i++)
    {
        for (j = 0; j < _countof(aFormats); j++)
        {
            Test_Line(aSizes[i].cSource, aSizes[i].cDest, FALSE, aFormats[j].cBits, aFormats[j].b565, 0);
            Test_Line(aSizes[i].cSource, aSizes[i].cDest, TRUE, aFormats[j].cBits, aFormats[j].b565, AC_SRC_ALPHA);
        }
    }
    Test_Clipped(50000);
    Test_Icon(50000);
}
