/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for PatBlt
 * PROGRAMMERS:     Timo Kreuzer
 *                  Katayama Hirofumi MZ
 */

#include "precomp.h"

HBITMAP ghbmpTarget;
PULONG gpulTargetBits;
HDC hdcTarget;

/* Measured on Windows 10 (build 19045): with the null brush the operations that use no brush draw, the others do nothing,
   and all of them succeed */
static void Test_NullBrush(void)
{
    static const struct { DWORD rop; COLORREF black, white; } tests[] =
    {
        /* What becomes of a black and of a white pixel */
        { WHITENESS, RGB(255, 255, 255), RGB(255, 255, 255) },
        { BLACKNESS, RGB(0, 0, 0), RGB(0, 0, 0) },
        { DSTINVERT, RGB(255, 255, 255), RGB(0, 0, 0) },
        { PATCOPY, RGB(0, 0, 0), RGB(255, 255, 255) },
        { PATINVERT, RGB(0, 0, 0), RGB(255, 255, 255) },
        { 0x00AA0029, RGB(0, 0, 0), RGB(255, 255, 255) },
    };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 64, -48, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    unsigned int i, mono;
    void *bits;

    for (mono = 0; mono < 2; mono++)
    {
        HBITMAP hbm = mono ? CreateBitmap(64, 48, 1, 1, NULL) : CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        HGDIOBJ hbmOld = SelectObject(hdc, hbm);

        ok(hbm != NULL, "No bitmap\n");
        for (i = 0; i < _countof(tests); i++)
        {
            int x, y, wrong = 0;

            SelectObject(hdc, GetStockObject(WHITE_BRUSH));
            PatBlt(hdc, 0, 0, 64, 48, WHITENESS);
            PatBlt(hdc, 10, 10, 20, 20, BLACKNESS);
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            ok(PatBlt(hdc, 5, 4, 45, 36, tests[i].rop), "Operation 0x%08lx failed\n", tests[i].rop);
            for (y = 0; y < 48; y++)
            {
                for (x = 0; x < 64; x++)
                {
                    BOOL black = x >= 10 && x < 30 && y >= 10 && y < 30, in = x >= 5 && x < 50 && y >= 4 && y < 40;

                    if (GetPixel(hdc, x, y) != (!in ? RGB(255, 255, 255) : black ? tests[i].black : tests[i].white))
                        wrong++;
                }
            }
            ok(wrong == 0, "%s, operation 0x%08lx: %d wrong pixels\n", mono ? "monochrome bitmap" : "32 bpp",
               tests[i].rop, wrong);
        }
        SelectObject(hdc, GetStockObject(WHITE_BRUSH));
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
    }
    DeleteDC(hdc);
}

void Test_PatBlt_Params()
{
    BOOL ret;
    ULONG i, rop;
    HDC hdc;
    HBITMAP hBitmap;
    HGDIOBJ hOldBitmap;

    /* Test a rop that contains only the operation index */
    ret = PatBlt(hdcTarget, 0, 0, 1, 1, PATCOPY & 0x00FF0000);
    ok_long(ret, 1);

    /* Test a rop that contains arbitrary values outside the operation index */
    ret = PatBlt(hdcTarget, 0, 0, 1, 1, (PATCOPY & 0x00FF0000) | 0xab00cdef);
    ok_long(ret, 1);

    /* Test an invalid rop  */
    SetLastError(0);
    ok_long(PatBlt(hdcTarget, 0, 0, 1, 1, SRCCOPY) , 0);
    ok_err(0);

    /* Test all rops */
    for (i = 0; i < 256; i++)
    {
        rop = i << 16;
        ret = PatBlt(hdcTarget, 0, 0, 1, 1, rop);

        /* Only these should succeed (they use no source) */
        if ((i == 0) || (i == 5) || (i == 10) || (i == 15) || (i == 80) ||
            (i == 85) || (i == 90) || (i == 95) || (i == 160) || (i == 165) ||
            (i == 170) || (i == 175) || (i == 240) || (i == 245) ||
            (i == 250) || (i == 255))
        {
            ok(ret == 1, "index %ld failed, but should succeed\n", i);
        }
        else
        {
            ok(ret == 0, "index %ld succeeded, but should fail\n", i);
        }
    }

    /* Test quaternary rop, the background part is simply ignored */
    ret = PatBlt(hdcTarget, 0, 0, 1, 1, MAKEROP4(PATCOPY, PATINVERT));
    ok_long(ret, 1);
    ret = PatBlt(hdcTarget, 0, 0, 1, 1, MAKEROP4(PATCOPY, SRCCOPY));
    ok_long(ret, 1);
    ret = PatBlt(hdcTarget, 0, 0, 1, 1, MAKEROP4(SRCCOPY, PATCOPY));
    ok_long(ret, 0);

    /* Test an info DC */
    hdc = CreateICA("DISPLAY", NULL, NULL, NULL);
    ok(hdc != 0, "\n");
    SetLastError(0);
    ok_long(PatBlt(hdc, 0, 0, 1, 1, PATCOPY), 1);
    ok_err(0);
    DeleteDC(hdc);

    /* Test a mem DC without selecting a bitmap */
    hdc = CreateCompatibleDC(NULL);
    ok(hdc != 0, "\n");
    ok_long(PatBlt(hdc, 0, 0, 1, 1, PATCOPY), 1);
    ok_err(0);
    DeleteDC(hdc);

    /* Test with bitmap and negative values */
    hdc = CreateCompatibleDC(NULL);
    hBitmap = CreateCompatibleBitmap(hdc, 8, 8);
    hOldBitmap = SelectObject(hdc, hBitmap);
    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    ok_long(PatBlt(hdc, 2, 2, -1, 1, PATCOPY), TRUE);
    ok_long(GetPixel(hdc, 1, 1), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 1, 2), RGB(255, 255, 255));
    ok_long(GetPixel(hdc, 1, 3), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 1), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 2), RGB(0, 0, 0));
    SetPixel(hdc, 1, 2, RGB(0, 0, 0));
    ok_long(PatBlt(hdc, 2, 2, 1, -1, PATCOPY), TRUE);
    ok_long(GetPixel(hdc, 1, 2), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 1, 3), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 1), RGB(255, 255, 255));
    ok_long(GetPixel(hdc, 2, 2), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 3), RGB(0, 0, 0));
    SetPixel(hdc, 2, 1, RGB(0, 0, 0));
    ok_long(PatBlt(hdc, 3, 2, -2, -1, PATCOPY), TRUE);
    ok_long(GetPixel(hdc, 0, 2), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 0, 3), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 1, 1), RGB(255, 255, 255));
    ok_long(GetPixel(hdc, 1, 2), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 1, 3), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 1), RGB(255, 255, 255));
    ok_long(GetPixel(hdc, 2, 2), RGB(0, 0, 0));
    ok_long(GetPixel(hdc, 2, 3), RGB(0, 0, 0));
    DeleteObject(SelectObject(hdc, hOldBitmap));
    DeleteDC(hdc);
}

void Test_BrushOrigin()
{
    ULONG aulBits[2] = {0x5555AAAA, 0};
    HBITMAP hbmp;
    HBRUSH hbr;
    BOOL ret;

    hbmp = CreateBitmap(2, 2, 1, 1, aulBits);
    if (!hbmp)
    {
        printf("Couln not create a bitmap\n");
        return;
    }

    hbr = CreatePatternBrush(hbmp);
    if (!hbr)
    {
        printf("Couln not create a bitmap\n");
        return;
    }

    if (!SelectObject(hdcTarget, hbr))
    {
        printf("failed to select pattern brush\n");
        return;
    }

    ret = PatBlt(hdcTarget, 0, 0, 2, 2, PATCOPY);
    ok_long(ret, 1);
    ok_long(gpulTargetBits[0], 0xffffff);
    ok_long(gpulTargetBits[1], 0);
    ok_long(gpulTargetBits[16], 0);
    ok_long(gpulTargetBits[17], 0xffffff);
    //printf("0x%lx, 0x%lx\n", gpulTargetBits[0], gpulTargetBits[1]);

    ret = PatBlt(hdcTarget, 1, 0, 2, 2, PATCOPY);
    ok_long(ret, 1);
    ok_long(gpulTargetBits[0], 0xffffff);
    ok_long(gpulTargetBits[1], 0);
    ok_long(gpulTargetBits[2], 0xffffff);
    ok_long(gpulTargetBits[16], 0);
    ok_long(gpulTargetBits[17], 0xffffff);
    ok_long(gpulTargetBits[18], 0);
}

START_TEST(PatBlt)
{
    BITMAPINFO bmi;

    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = 16;
    bmi.bmiHeader.biHeight = -16;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    bmi.bmiHeader.biSizeImage = 0;
    bmi.bmiHeader.biXPelsPerMeter = 1;
    bmi.bmiHeader.biYPelsPerMeter = 1;
    bmi.bmiHeader.biClrUsed = 0;
    bmi.bmiHeader.biClrImportant = 0;
    ghbmpTarget = CreateDIBSection(NULL,
                                   &bmi,
                                   DIB_RGB_COLORS,
                                   (PVOID*)&gpulTargetBits,
                                   NULL,
                                   0);
    if (!ghbmpTarget)
    {
        printf("Couln not create target bitmap\n");
        return;
    }

    hdcTarget = CreateCompatibleDC(0);
    if (!hdcTarget)
    {
        printf("Couln not create target dc\n");
        return;
    }

    if (!SelectObject(hdcTarget, ghbmpTarget))
    {
        printf("Failed to select bitmap\n");
        return;
    }

    Test_PatBlt_Params();

    Test_BrushOrigin();

    Test_NullBrush();
}
