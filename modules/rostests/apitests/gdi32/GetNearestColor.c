/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for GetNearestColor with a DIBINDEX color
 */

#include "precomp.h"

START_TEST(GetNearestColor)
{
    HDC hdc, hdcMem;
    HBITMAP hbmDIB, hbmOld;
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), 2, 2, 1, 32, BI_RGB}};
    PVOID pvBits;
    COLORREF cr;
    int bpp[] = {32, 16};
    int i;

    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);
    ok(hdcMem != NULL, "CreateCompatibleDC failed\n");

    /* A DIBINDEX on a surface without an indexed palette keeps its RGB part (Windows 10) */
    for (i = 0; i < 2; i++)
    {
        bmi.bmiHeader.biBitCount = bpp[i];
        bmi.bmiHeader.biCompression = BI_RGB;
        hbmDIB = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
        ok(hbmDIB != NULL, "CreateDIBSection failed\n");
        hbmOld = SelectObject(hdcMem, hbmDIB);
        cr = GetNearestColor(hdcMem, 0x10FF0005);
        /* Windows 10 keeps the RGB part exactly; at 16 bpp we still round to the 5 bit channels (0x00FF0000) */
        todo_ros_if(bpp[i] == 16) ok(cr == 0x00FF0005, "%d bpp: GetNearestColor(DIBINDEX) returned 0x%08lx\n", bpp[i], cr);
        SelectObject(hdcMem, hbmOld);
        DeleteObject(hbmDIB);
    }

    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
}
