/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for ExtTextOutW option bits
 */

#include "precomp.h"

#ifndef ETO_REVERSE_INDEX_MAP
#define ETO_REVERSE_INDEX_MAP 0x10000
#endif

START_TEST(ExtTextOutW)
{
    HDC hdc, hdcMem;
    HBITMAP hbm, hbmOld;
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), 32, 32, 1, 32, BI_RGB}};
    PVOID pvBits;
    WCHAR sz[] = L"Ab";
    BOOL ret;

    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);
    hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    hbmOld = SelectObject(hdcMem, hbm);

    /* The gdi32 function accepts ETO_REVERSE_INDEX_MAP (the kernel call does not) */
    SetLastError(0xdeadbeef);
    ret = ExtTextOutW(hdcMem, 0, 0, ETO_REVERSE_INDEX_MAP, NULL, sz, 2, NULL);
    ok(ret == TRUE, "ExtTextOutW with ETO_REVERSE_INDEX_MAP returned %d\n", ret);
    ret = ExtTextOutW(hdcMem, 0, 0, ETO_REVERSE_INDEX_MAP | ETO_GLYPH_INDEX, NULL, sz, 2, NULL);
    ok(ret == TRUE, "ExtTextOutW with ETO_REVERSE_INDEX_MAP | ETO_GLYPH_INDEX returned %d\n", ret);

    /* Unknown option bits are refused */
    SetLastError(0xdeadbeef);
    ret = ExtTextOutW(hdcMem, 0, 0, 0x80000000, NULL, sz, 2, NULL);
    ok(ret == FALSE, "ExtTextOutW with an unknown bit returned %d\n", ret);

    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
}
