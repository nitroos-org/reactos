/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         CreateDIBSection: colour table size and usage (cells measured on Windows 10)
 */

#include "precomp.h"

static void
TestCell(int bpp, DWORD clrUsed, UINT usage, BOOL expectOk, DWORD expectClr)
{
    struct { BITMAPINFOHEADER h; RGBQUAD c[300]; } bmi;
    HDC hdc = GetDC(NULL);
    PVOID pv = NULL;
    HBITMAP hbm;
    DIBSECTION ds;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.h.biSize = sizeof(BITMAPINFOHEADER);
    bmi.h.biWidth = 8;
    bmi.h.biHeight = 8;
    bmi.h.biPlanes = 1;
    bmi.h.biBitCount = bpp;
    bmi.h.biClrUsed = clrUsed;

    SetLastError(0xdeadbeef);
    hbm = CreateDIBSection(hdc, (BITMAPINFO*)&bmi, usage, &pv, NULL, 0);
    ok((hbm != NULL) == expectOk, "bpp %d clrUsed %lu usage %u: hbm %p\n", bpp, clrUsed, usage, hbm);
    if (!expectOk)
    {
        ok(GetLastError() == ERROR_INVALID_PARAMETER, "bpp %d usage %u: error %lu\n", bpp, usage, GetLastError());
    }
    if (hbm)
    {
        ZeroMemory(&ds, sizeof(ds));
        GetObjectW(hbm, sizeof(ds), &ds);
        ok(ds.dsBmih.biClrUsed == expectClr, "bpp %d clrUsed %lu: reported %lu, expected %lu\n",
           bpp, clrUsed, ds.dsBmih.biClrUsed, expectClr);
        DeleteObject(hbm);
    }
    ReleaseDC(NULL, hdc);
}

START_TEST(CreateDIBSection)
{
    TestCell(1, 5, DIB_RGB_COLORS, TRUE, 2);
    TestCell(4, 20, DIB_RGB_COLORS, TRUE, 16);
    TestCell(8, 300, DIB_RGB_COLORS, TRUE, 256);
    TestCell(1, 2, DIB_RGB_COLORS, TRUE, 2);
    TestCell(4, 16, DIB_RGB_COLORS, TRUE, 16);
    TestCell(8, 0, DIB_RGB_COLORS, TRUE, 256);
    TestCell(8, 0, DIB_PAL_COLORS, TRUE, 256);
    TestCell(1, 5, DIB_PAL_COLORS, TRUE, 2);
    TestCell(8, 0, 2, FALSE, 0);
    TestCell(8, 0, 3, FALSE, 0);
    TestCell(24, 0, 2, FALSE, 0);
    TestCell(24, 0, 3, FALSE, 0);
}
