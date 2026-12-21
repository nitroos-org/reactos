/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         The key of a transparent copy from a 1 bpp source is compared as a colour
 */

#include "precomp.h"

#define CX 64
#define CY 16

#define COL_GREEN   RGB(0, 255, 0)
#define COL_FORE    RGB(0, 0, 255)
#define COL_BACK    RGB(255, 255, 0)

typedef enum { DST_DIB32, DST_DIB24, DST_DDB } DST;

static const char *DstName(DST dst) { return dst == DST_DIB32 ? "32 bpp DIB" : dst == DST_DIB24 ? "24 bpp DIB" : "compatible bitmap"; }

/* The source is 64x16, the left half is 0 bits, the right half 1 bits. Returns the colour found at the left
   and at the right of the destination, which was green before. */
static BOOL Run(DST dst, COLORREF key, COLORREF *pLeft, COLORREF *pRight)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdcSrc = CreateCompatibleDC(hdcScreen), hdcDst = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmSrc, hbmDst, hbmSrcOld, hbmDstOld;
    BOOL ret;
    UINT y;

    {
        BYTE abWide[CY * 8];

        for (y = 0; y < CY; y++)
        {
            memset(abWide + y * 8, 0x00, 4);
            memset(abWide + y * 8 + 4, 0xFF, 4);
        }
        hbmSrc = CreateBitmap(CX, CY, 1, 1, NULL);
        SetBitmapBits(hbmSrc, sizeof(abWide), abWide);
    }
    hbmSrcOld = SelectObject(hdcSrc, hbmSrc);

    if (dst == DST_DDB)
    {
        hbmDst = CreateCompatibleBitmap(hdcScreen, CX, CY);
    }
    else
    {
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
        PVOID pv;

        bmi.bmiHeader.biBitCount = (dst == DST_DIB32) ? 32 : 24;
        hbmDst = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &pv, NULL, 0);
    }
    hbmDstOld = SelectObject(hdcDst, hbmDst);

    {
        RECT rc = { 0, 0, CX, CY };
        HBRUSH hbr = CreateSolidBrush(COL_GREEN);
        FillRect(hdcDst, &rc, hbr);
        DeleteObject(hbr);
    }

    /* The colours a monochrome bitmap is drawn in */
    SetTextColor(hdcDst, COL_FORE);
    SetBkColor(hdcDst, COL_BACK);
    SetTextColor(hdcSrc, COL_FORE);
    SetBkColor(hdcSrc, COL_BACK);

    ret = GdiTransparentBlt(hdcDst, 0, 0, CX, CY, hdcSrc, 0, 0, CX, CY, key);
    *pLeft = GetPixel(hdcDst, 2, 2);
    *pRight = GetPixel(hdcDst, 60, 2);

    SelectObject(hdcSrc, hbmSrcOld);
    SelectObject(hdcDst, hbmDstOld);
    DeleteObject(hbmSrc);
    DeleteObject(hbmDst);
    DeleteDC(hdcSrc);
    DeleteDC(hdcDst);
    ReleaseDC(NULL, hdcScreen);
    return ret;
}

static void Check(DST dst, COLORREF key, COLORREF expLeft, COLORREF expRight)
{
    COLORREF left, right;
    BOOL ret = Run(dst, key, &left, &right);

    ok(ret, "%s, 1 bpp bitmap source, key %06lx: failed\n", DstName(dst), key);
    ok(left == expLeft && right == expRight,
       "%s, 1 bpp bitmap source, key %06lx: left %06lx right %06lx, expected %06lx and %06lx\n",
       DstName(dst), key, left, right, expLeft, expRight);
}

START_TEST(TransparentBltMono)
{
    DST dst;

    for (dst = DST_DIB32; dst <= DST_DDB; dst++)
    {
        /* Measured on Windows 10, for all three destinations. The bitmap is black on the left (0 bits) and white
           on the right (1 bits). The key is a colour: it picks the bit whose colour (black or white) is nearest.
           What is drawn is what a plain copy gives: text colour for 0 bits, background colour for 1 bits. */
        Check(dst, RGB(255, 255, 255), COL_FORE, COL_GREEN);
        Check(dst, RGB(0, 0, 0), COL_GREEN, COL_BACK);
        Check(dst, RGB(255, 0, 0), COL_GREEN, COL_BACK);
    }
}
