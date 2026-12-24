/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for FrameRgn
 * PROGRAMMERS:     Timo Kreuzer
 */

#include "precomp.h"

#include <gditools.h>

#if 0
BOOL
MyFrameRgn(
    HDC hdc,
    HRGN hrgn,
    HBRUSH hbr,
    INT cx,
    INT cy)
{
    HRGN hrgnTemp;

    hrgnTemp = CreateRectRgn(0, 0, 0, 0);
    if (hrgnTemp == NULL)
    {
        return FALSE;
    }

    if (CombineRgn(hrgnTemp, hrgn, NULL, RGN_COPY) == ERROR)
        goto Failure;

    if (OffsetRgn(hrgn, cx, cy) == ERROR)
        goto Failure;

    if (CombineRgn(hrgnTemp, hrgnTemp, hrgn, RGN_AND) == ERROR)
        goto Failure;

    if (OffsetRgn(hrgn, -2 * cx, 0) == ERROR)
        goto Failure;

    if (CombineRgn(hrgnTemp, hrgnTemp, hrgn, RGN_AND) == ERROR)
        goto Failure;

    if (OffsetRgn(hrgn, 0, -2 * cy) == ERROR)
        goto Failure;

    if (CombineRgn(hrgnTemp, hrgnTemp, hrgn, RGN_AND) == ERROR)
        goto Failure;

    if (OffsetRgn(hrgn, 2 * cx, 0) == ERROR)
        goto Failure;

    if (CombineRgn(hrgnTemp, hrgnTemp, hrgn, RGN_AND) == ERROR)
        goto Failure;

    if (OffsetRgn(hrgn, -cx, cy) == ERROR)
        goto Failure;

    if (CombineRgn(hrgnTemp, hrgn, hrgnTemp, RGN_DIFF) == ERROR)
        goto Failure;

    if (!FillRgn(hdc, hrgnTemp, hbr))
        goto Failure;

    DeleteObject(hrgnTemp);
    return TRUE;

Failure:
    DeleteObject(hrgnTemp);
    return FALSE;
}
#endif // 0

static
void
CheckBitmapBitsWithLine(
    ULONG Line,
    HDC hdc,
    UINT cx,
    UINT cy,
    PUCHAR pjBits,
    COLORREF *pcrColors)
{
    UINT x, y, i;

    for (y = 0; y < cy; y++)
    {
        for (x = 0; x < cy; x++)
        {
            i = y * cx + x;
            ok(GetPixel(hdc, x, y) == pcrColors[pjBits[i]],
               "Wrong pixel at (%u,%u): expected 0x%08lx, got 0x%08lx\n",
               x, y, pcrColors[pjBits[i]], GetPixel(hdc, x, y));
        }
    }
}

#define CheckBitmapBits(hdc,cx,cy,pj,pcr) \
    CheckBitmapBitsWithLine(__LINE__, hdc,cx,cy,pj,pcr)

void Test_FrameRgn()
{
    RECT rc = {0, 0, 8, 8 };
    HRGN hrgn1, hrgn2;
    BOOL bRet;
    UCHAR ajBits[64] = {
        0, 0, 0, 0, 0, 0, 0, 0, // 0000000
        0, 1, 1, 1, 1, 0, 0, 0, // 0****00
        0, 1, 2, 2, 1, 0, 0, 0, // 0*xx**0
        0, 1, 2, 2, 1, 1, 1, 0, // 0*xxx*0
        0, 1, 1, 1, 2, 2, 1, 0, // 0**xx*0
        0, 0, 0, 1, 2, 2, 1, 0, // 00****0
        0, 0, 0, 1, 1, 1, 1, 0, // 0000000
        0, 0, 0, 0, 0, 0, 0, 0  // 0000000
    };
    COLORREF acrColors[16] = {RGB(0,0,0), RGB(255,255,255), RGB(128,128,128), 0};

    FillRect(ghdcDIB32, &rc, GetStockObject(BLACK_BRUSH));

    hrgn1 = CreateRectRgn(1, 1, 5, 5);
    ok(hrgn1 != NULL, "failed to create region\n");

    hrgn2 = CreateRectRgn(3, 3, 7, 7);
    ok(hrgn1 != NULL, "failed to create region\n");

    CombineRgn(hrgn1, hrgn1, hrgn2, RGN_OR);

    bRet = FillRgn(ghdcDIB32, hrgn1, GetStockObject(GRAY_BRUSH));
    ok(bRet != 0, "FrameRgn failed\n");

    bRet = FrameRgn(ghdcDIB32, hrgn1, GetStockObject(WHITE_BRUSH), 1, 1);
    ok(bRet != 0, "FrameRgn failed\n");

    CheckBitmapBits(ghdcDIB32, 8, 8, ajBits, acrColors);

}

/* The frame of a region that is one rectangle: each of its pixels is drawn, and none beside it or inside.
 * Measured on Windows: with a side of 0 the call fails and draws nothing */
static void Test_FrameRgn_Rectangle(void)
{
    static const SIZE Frames[] = { { 3, 3 }, { 1, 1 }, { 2, 5 }, { 5, 2 }, { 16, 13 }, { 17, 14 }, { 50, 50 }, { 2, 0 }, { 0, 2 }, { 0, 0 } };
    static const RECT rc = { 6, 5, 40, 33 };
    HBITMAP hbm, hbmOld;
    HRGN hrgn;
    HDC hdc;
    UINT i, cDrawn, cWrong;
    INT x, y;

    hdc = CreateCompatibleDC(NULL);
    hbm = CreateBitmap(48, 40, 1, 32, NULL);
    hbmOld = SelectObject(hdc, hbm);
    hrgn = CreateRectRgnIndirect(&rc);
    ok(hdc != NULL && hbmOld != NULL && hrgn != NULL, "no DC, bitmap or region\n");

    for (i = 0; i < _countof(Frames); i++)
    {
        BOOL bHasFrame = Frames[i].cx != 0 && Frames[i].cy != 0;
        BOOL bRet;

        PatBlt(hdc, 0, 0, 48, 40, BLACKNESS);
        bRet = FrameRgn(hdc, hrgn, GetStockObject(WHITE_BRUSH), Frames[i].cx, Frames[i].cy);
        ok(!bRet == !bHasFrame, "%ld x %ld: FrameRgn returned %d\n", Frames[i].cx, Frames[i].cy, bRet);
        cDrawn = cWrong = 0;
        for (y = 0; y < 40; y++)
        {
            for (x = 0; x < 48; x++)
            {
                BOOL bFrame = bHasFrame && x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom &&
                              (x < rc.left + Frames[i].cx || x >= rc.right - Frames[i].cx ||
                               y < rc.top + Frames[i].cy || y >= rc.bottom - Frames[i].cy);
                BOOL bDrawn = GetPixel(hdc, x, y) != RGB(0, 0, 0);

                cDrawn += bDrawn;
                cWrong += bDrawn != bFrame;
            }
        }
        ok(cWrong == 0, "%ld x %ld: %u pixels drawn, %u pixels are wrong\n", Frames[i].cx, Frames[i].cy, cDrawn, cWrong);
    }

    DeleteObject(hrgn);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

START_TEST(FrameRgn)
{
    ok(GdiToolsInit(), "GdiToolsInit failed\n");

    Test_FrameRgn();
    Test_FrameRgn_Rectangle();
}
