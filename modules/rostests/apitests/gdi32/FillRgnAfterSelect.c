/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FillRgn and PaintRgn on a memory DC cover the whole region after a larger bitmap was selected
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SMALL_CX 40
#define SMALL_CY 30
#define BIG_CX 200
#define BIG_CY 150

static
HBITMAP
CreateDib(int cx, int cy, DWORD **ppBits)
{
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB}};
    void *pv = NULL;
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pv, NULL, 0);

    *ppBits = pv;
    return hbm;
}

static
void
TestFill(BOOL bPaint, BOOL bClipBox)
{
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *pSmall, *pBig;
    HBITMAP hbmSmall = CreateDib(SMALL_CX, SMALL_CY, &pSmall);
    HBITMAP hbmBig = CreateDib(BIG_CX, BIG_CY, &pBig);
    HBITMAP hbmOld;
    HBRUSH hbr = CreateSolidBrush(RGB(255, 0, 0));
    HBRUSH hbrOld;
    HRGN hrgn = CreateRectRgn(0, 0, BIG_CX, BIG_CY);
    RECT rc;
    int i, wrong = 0;

    ok(hdc && hbmSmall && hbmBig && hbr && hrgn, "setup failed\n");
    if (!hdc || !hbmSmall || !hbmBig || !hbr || !hrgn)
        goto done;

    hbmOld = SelectObject(hdc, hbmSmall);
    if (bClipBox)
    {
        /* Makes the clipping state of the DC current for the small bitmap */
        ok(GetClipBox(hdc, &rc) == SIMPLEREGION, "GetClipBox failed\n");
        ok(rc.right == SMALL_CX && rc.bottom == SMALL_CY, "clip box %ld,%ld\n", rc.right, rc.bottom);
    }
    else
    {
        SelectClipRgn(hdc, hrgn);
        SelectClipRgn(hdc, NULL);
        PatBlt(hdc, 0, 0, SMALL_CX, SMALL_CY, BLACKNESS);
    }

    ok(SelectObject(hdc, hbmBig) == hbmSmall, "SelectObject failed\n");
    memset(pBig, 0, BIG_CX * BIG_CY * sizeof(DWORD));
    hbrOld = SelectObject(hdc, hbr);
    if (bPaint)
        ok(PaintRgn(hdc, hrgn), "PaintRgn failed\n");
    else
        ok(FillRgn(hdc, hrgn, hbr), "FillRgn failed\n");
    SelectObject(hdc, hbrOld);
    GdiFlush();

    for (i = 0; i < BIG_CX * BIG_CY; i++)
    {
        if ((pBig[i] & 0xFFFFFF) != 0xFF0000)
            wrong++;
    }
    ok(wrong == 0, "paint=%d clipbox=%d: %d of %d pixels not filled (pixel at 150,100: %08lx)\n",
       bPaint, bClipBox, wrong, BIG_CX * BIG_CY, pBig[100 * BIG_CX + 150]);

    SelectObject(hdc, hbmOld);
done:
    if (hrgn)
        DeleteObject(hrgn);
    if (hbr)
        DeleteObject(hbr);
    if (hbmBig)
        DeleteObject(hbmBig);
    if (hbmSmall)
        DeleteObject(hbmSmall);
    if (hdc)
        DeleteDC(hdc);
}

START_TEST(FillRgnAfterSelect)
{
    TestFill(FALSE, TRUE);
    TestFill(FALSE, FALSE);
    TestFill(TRUE, TRUE);
    TestFill(TRUE, FALSE);
}
