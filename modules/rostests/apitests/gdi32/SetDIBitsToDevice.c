/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for SetDIBitsToDevice
 * PROGRAMMERS:     Timo Kreuzer
 */

#include "precomp.h"

#include <gditools.h>

static void
Test_SetDIBitsToDevice_RleBounds(void)
{
    const BYTE rle8[] = {2, 1, 0, 4, 2, 3, 4, 5, 0, 1};
    const BYTE rle4[] = {2, 0x11, 0, 4, 0x23, 0x45, 0, 1};
    const BYTE delta[] = {0, 2, 9, 0, 2, 1, 0, 1};
    const BYTE absolute8[] = {0, 10, 1, 2, 3, 4, 5, 1, 2, 3, 4, 5, 0, 1};
    const BYTE absolute4[] = {0, 10, 0x12, 0x34, 0x51, 0x23, 0x45, 0, 0, 1};
    struct
    {
        BITMAPINFOHEADER header;
        RGBQUAD colors[16];
    } rleInfo;
    BITMAPINFO outputInfo;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    DWORD *pixels;
    UINT format, cut, pixel;

    ZeroMemory(&outputInfo, sizeof(outputInfo));
    outputInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    outputInfo.bmiHeader.biWidth = 16;
    outputInfo.bmiHeader.biHeight = -1;
    outputInfo.bmiHeader.biPlanes = 1;
    outputInfo.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    bitmap = CreateDIBSection(dc, &outputInfo, DIB_RGB_COLORS,
                              (void **)&pixels, NULL, 0);
    ok(dc && bitmap, "Could not create RLE destination\n");
    if (!dc || !bitmap)
    {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return;
    }
    old = SelectObject(dc, bitmap);

    ZeroMemory(&rleInfo, sizeof(rleInfo));
    rleInfo.header.biSize = sizeof(BITMAPINFOHEADER);
    rleInfo.header.biWidth = 8;
    rleInfo.header.biHeight = 1;
    rleInfo.header.biPlanes = 1;
    for (pixel = 0; pixel < 16; pixel++)
        rleInfo.colors[pixel].rgbRed = (BYTE)(pixel * 10);

    for (format = 0; format < 2; format++)
    {
        const BYTE *stream = format ? rle4 : rle8;
        UINT length = format ? sizeof(rle4) : sizeof(rle8);
        rleInfo.header.biBitCount = format ? 4 : 8;
        rleInfo.header.biCompression = format ? BI_RLE4 : BI_RLE8;
        rleInfo.header.biClrUsed = format ? 16 : 6;

        for (cut = 0; cut <= length; cut++)
        {
            ZeroMemory(pixels, 16 * sizeof(*pixels));
            rleInfo.header.biSizeImage = cut;
            SetDIBitsToDevice(dc, 0, 0, 8, 1, 0, 0, 0, 1, stream,
                              (BITMAPINFO *)&rleInfo, DIB_RGB_COLORS);
            if (cut >= 2)
            {
                ok(pixels[0] == 0x000a0000 && pixels[1] == 0x000a0000,
                   "RLE%u cut %u lost decoded run: %08lx,%08lx\n",
                   format ? 4 : 8, cut, pixels[0], pixels[1]);
            }
            else
                ok(!pixels[0] && !pixels[1], "RLE%u cut %u decoded incomplete run\n",
                   format ? 4 : 8, cut);
            for (pixel = 2; pixel < 6; pixel++)
            {
                UINT required = format ? 6 : 8;
                if (cut >= required)
                    ok(pixels[pixel] == pixel * 0x000a0000,
                       "RLE%u cut %u pixel %u: %08lx\n",
                       format ? 4 : 8, cut, pixel, pixels[pixel]);
                else
                    ok(!pixels[pixel], "RLE%u cut %u decoded past input at pixel %u: %08lx\n",
                       format ? 4 : 8, cut, pixel, pixels[pixel]);
            }
            for (pixel = 8; pixel < 16; pixel++)
                ok(!pixels[pixel], "RLE%u cut %u wrote past destination\n",
                   format ? 4 : 8, cut);
        }

        for (cut = 0; cut < 2; cut++)
        {
            const BYTE *stream = cut ? (format ? absolute4 : absolute8) : delta;
            UINT length = cut ? (format ? sizeof(absolute4) : sizeof(absolute8)) : sizeof(delta);
            ZeroMemory(pixels, 16 * sizeof(*pixels));
            rleInfo.header.biSizeImage = length;
            SetDIBitsToDevice(dc, 0, 0, 8, 1, 0, 0, 0, 1, stream,
                              (BITMAPINFO *)&rleInfo, DIB_RGB_COLORS);
            for (pixel = 8; pixel < 16; pixel++)
                ok(!pixels[pixel], "RLE%u %s wrote past destination\n",
                   format ? 4 : 8, cut ? "absolute" : "delta");
        }
    }

    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

static void
Test_SetDIBitsToDevice_Params()
{
    UCHAR ajBmiBuffer[sizeof(BITMAPINFO) + 4];
    PBITMAPINFO pbmi = (PBITMAPINFO)ajBmiBuffer;
    ULONG aulBits[16];
    INT ret;

    /* Setup the bitmap info */
    pbmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    pbmi->bmiHeader.biWidth = 2;
    pbmi->bmiHeader.biHeight = -4;
    pbmi->bmiHeader.biPlanes = 1;
    pbmi->bmiHeader.biBitCount = 32;
    pbmi->bmiHeader.biCompression = BI_RGB;
    pbmi->bmiHeader.biSizeImage = 0;
    pbmi->bmiHeader.biXPelsPerMeter = 0;
    pbmi->bmiHeader.biYPelsPerMeter = 0;
    pbmi->bmiHeader.biClrUsed = 0;
    pbmi->bmiHeader.biClrImportant = 0;

    /* Test a normal operation */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Test hdc == NULL */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(NULL,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(ERROR_INVALID_HANDLE);

    /* Test truncated hdc */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice((HDC)((ULONG_PTR)ghdcDIB32 & 0xFFFF),
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(ERROR_INVALID_HANDLE);

    /* Test invalid ColorUse */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            7);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* test unaligned buffer */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            (BYTE*)aulBits + 1, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* test unaligned and huge scanline buffer */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            20000000, // cScanLines,
                            (BYTE*)aulBits + 1, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* test unaligned illegal buffer */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            (BYTE*)0x7fffffff, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* Test negative XDest */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            -100, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Test huge XDest */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            LONG_MAX, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Test XSrc outside of the DIB */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            100, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Test YSrc outside of the DIB */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            100, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Test uStartScan outside of the DIB */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            100, // uStartScan,
                            5, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 5);
    ok_err(0xdeadc0de);

    /* Test cScanLines larger than the DIB */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            7, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 7);
    ok_err(0xdeadc0de);

    /* Test large cScanlines */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2000, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* Test uStartScan and cScanLines larger than the DIB */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            100, // uStartScan,
                            7, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 7);
    ok_err(0xdeadc0de);

    /* Test lpvBits == NULL */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            NULL, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* Test pbmi == NULL */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            NULL,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

    /* Test huge positive DIB height, result is limited to dwHeight */
    pbmi->bmiHeader.biHeight = 10000;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            1, // YDest,
                            2, // dwWidth,
                            3, // dwHeight,
                            0, // XSrc,
                            1, // YSrc,
                            0, // uStartScan,
                            7, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 4);
    ok_err(0xdeadc0de);

    /* Test huge negative DIB height */
    pbmi->bmiHeader.biHeight = -10000;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            7, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 7);
    ok_err(0xdeadc0de);

    /* Test what happens when we cause an integer overflow */
    pbmi->bmiHeader.biHeight = LONG_MIN;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 2);
    ok_err(0xdeadc0de);

    /* Now also test a huge value of uStartScan */
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            abs(pbmi->bmiHeader.biHeight) - 3, // uStartScan,
                            9, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 3);
    ok_err(0xdeadc0de);

    /* Now also test a huge value of uStartScan */
    pbmi->bmiHeader.biHeight = LONG_MIN + 1;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            abs(pbmi->bmiHeader.biHeight) - 3, // uStartScan,
                            9, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 5);
    ok_err(0xdeadc0de);

    /* Now also test a huge value of uStartScan */
    pbmi->bmiHeader.biHeight = LONG_MIN + 7;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            abs(pbmi->bmiHeader.biHeight) - 3, // uStartScan,
                            32, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 17);
    ok_err(0xdeadc0de);

    /* Test invalid bitmap info header */
    pbmi->bmiHeader.biSize = 0;
    SetLastError(0xdeadc0de);
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);
    ok_dec(ret, 0);
    ok_err(0xdeadc0de);

}


static void
Test_SetDIBitsToDevice()
{
    UCHAR ajBmiBuffer[sizeof(BITMAPINFO) + 4];
    PBITMAPINFO pbmi = (PBITMAPINFO)ajBmiBuffer;
    ULONG aulBits[16];
    INT ret;

    /* Setup the bitmap info */
    pbmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    pbmi->bmiHeader.biWidth = 2;
    pbmi->bmiHeader.biHeight = -2;
    pbmi->bmiHeader.biPlanes = 1;
    pbmi->bmiHeader.biBitCount = 32;
    pbmi->bmiHeader.biCompression = BI_RGB;
    pbmi->bmiHeader.biSizeImage = 0;
    pbmi->bmiHeader.biXPelsPerMeter = 0;
    pbmi->bmiHeader.biYPelsPerMeter = 0;
    pbmi->bmiHeader.biClrUsed = 0;
    pbmi->bmiHeader.biClrImportant = 0;

    /* Set pixels */
    aulBits[0] = 0x11000000;
    aulBits[1] = 0x00000011;
    aulBits[2] = 0xFF000000;
    aulBits[3] = 0x000000FF;


    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 2);
    ok_hex((*gpDIB32)[0][0], 0x11000000);
    ok_hex((*gpDIB32)[0][1], 0x00000011);
    ok_hex((*gpDIB32)[0][2], 0x00000000);
    ok_hex((*gpDIB32)[0][3], 0x00000000);
    ok_hex((*gpDIB32)[1][0], 0xFF000000);
    ok_hex((*gpDIB32)[1][1], 0x000000FF);
    ok_hex((*gpDIB32)[1][2], 0x00000000);
    ok_hex((*gpDIB32)[1][3], 0x00000000);

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            1, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 2);
    ok_hex((*gpDIB32)[0][0], 0x00000000);
    ok_hex((*gpDIB32)[0][1], 0x00000000);
    ok_hex((*gpDIB32)[0][2], 0x00000000);
    ok_hex((*gpDIB32)[0][3], 0x00000000);
    ok_hex((*gpDIB32)[1][0], 0x11000000);
    ok_hex((*gpDIB32)[1][1], 0x00000011);
    ok_hex((*gpDIB32)[1][2], 0x00000000);
    ok_hex((*gpDIB32)[1][3], 0x00000000);
    ok_hex((*gpDIB32)[2][0], 0xFF000000);
    ok_hex((*gpDIB32)[2][1], 0x000000FF);
    ok_hex((*gpDIB32)[2][2], 0x00000000);
    ok_hex((*gpDIB32)[2][3], 0x00000000);

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            1, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 1);
    ok_hex((*gpDIB32)[0][0], 0x00000000);
    ok_hex((*gpDIB32)[0][1], 0x00000000);
    ok_hex((*gpDIB32)[0][2], 0x00000000);
    ok_hex((*gpDIB32)[0][3], 0x00000000);
    ok_hex((*gpDIB32)[1][0], 0x11000000);
    ok_hex((*gpDIB32)[1][1], 0x00000011);
    ok_hex((*gpDIB32)[1][2], 0x00000000);
    ok_hex((*gpDIB32)[1][3], 0x00000000);
#if 0

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            1, // uStartScan,
                            1, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 1);
    todo_ros ok_hex(pulDIB32Bits[0], 0x11000000);
    todo_ros ok_hex(pulDIB32Bits[1], 0x00000011);
    ok_hex(pulDIB32Bits[2], 0x00000000);
    ok_hex(pulDIB32Bits[3], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[4], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[5], 0x00000000);
    ok_hex(pulDIB32Bits[6], 0x00000000);
    ok_hex(pulDIB32Bits[7], 0x00000000);

    /*****************/

    /* Use bottom-up bitmap */
    pbmi->bmiHeader.biHeight = 2;

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 2);
    ok_hex(pulDIB32Bits[0], 0xFF000000);
    ok_hex(pulDIB32Bits[1], 0x000000FF);
    ok_hex(pulDIB32Bits[2], 0x00000000);
    ok_hex(pulDIB32Bits[3], 0x00000000);
    ok_hex(pulDIB32Bits[4], 0x11000000);
    ok_hex(pulDIB32Bits[5], 0x00000011);
    ok_hex(pulDIB32Bits[6], 0x00000000);
    ok_hex(pulDIB32Bits[7], 0x00000000);

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            1, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            2, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 2);
    ok_hex(pulDIB32Bits[0], 0x00000000);
    ok_hex(pulDIB32Bits[1], 0x00000000);
    ok_hex(pulDIB32Bits[2], 0x00000000);
    ok_hex(pulDIB32Bits[3], 0x00000000);
    ok_hex(pulDIB32Bits[4], 0xFF000000);
    ok_hex(pulDIB32Bits[5], 0x000000FF);
    ok_hex(pulDIB32Bits[6], 0x00000000);
    ok_hex(pulDIB32Bits[7], 0x00000000);
    ok_hex(pulDIB32Bits[8], 0x11000000);
    ok_hex(pulDIB32Bits[9], 0x00000011);
    ok_hex(pulDIB32Bits[10], 0x00000000);
    ok_hex(pulDIB32Bits[11], 0x00000000);

    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            0, // uStartScan,
                            1, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 1);
    todo_ros ok_hex(pulDIB32Bits[0], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[1], 0x00000000);
    ok_hex(pulDIB32Bits[2], 0x00000000);
    ok_hex(pulDIB32Bits[3], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[4], 0x11000000);
    todo_ros ok_hex(pulDIB32Bits[5], 0x00000011);
    ok_hex(pulDIB32Bits[6], 0x00000000);
    ok_hex(pulDIB32Bits[7], 0x00000000);


    memset(gpDIB32, 0, sizeof(*gpDIB32));
    ret = SetDIBitsToDevice(ghdcDIB32,
                            0, // XDest,
                            0, // YDest,
                            2, // dwWidth,
                            2, // dwHeight,
                            0, // XSrc,
                            0, // YSrc,
                            1, // uStartScan,
                            1, // cScanLines,
                            aulBits, // lpvBits,
                            pbmi,
                            DIB_RGB_COLORS);

    ok_dec(ret, 1);
    todo_ros ok_hex(pulDIB32Bits[0], 0x11000000);
    todo_ros ok_hex(pulDIB32Bits[1], 0x00000011);
    ok_hex(pulDIB32Bits[2], 0x00000000);
    ok_hex(pulDIB32Bits[3], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[4], 0x00000000);
    todo_ros ok_hex(pulDIB32Bits[5], 0x00000000);
    ok_hex(pulDIB32Bits[6], 0x00000000);
    ok_hex(pulDIB32Bits[7], 0x00000000);
#endif
}


/* Which buffer line SetDIBitsToDevice copies to each of 24 destination rows ('.': none; 'a' is line 10), and what it
   returns, for partial source rectangles and scan ranges of images with 8 or 20 lines. Measured on Windows 10 */
static const struct
{
    int Height, YDest, cy, YSrc, StartScan, ScanLines, Ret;
    const char *Rows;
} ScanCases[] =
{
    { 8, 4, 1, -2, 0, 3, 0, "........................" },
    { 8, 4, 1, -2, 0, 8, 0, "........................" },
    { 8, 4, 1, -2, 0, 10, 0, "........................" },
    { 8, 4, 1, -2, 2, 3, 0, "........................" },
    { 8, 4, 1, -2, 2, 8, 0, "........................" },
    { 8, 4, 1, -2, 2, 10, 0, "........................" },
    { 8, 4, 1, -2, 5, 3, 0, "........................" },
    { 8, 4, 1, -2, 5, 8, 0, "........................" },
    { 8, 4, 1, -2, 5, 10, 0, "........................" },
    { 8, 4, 1, -2, 7, 3, 0, "........................" },
    { 8, 4, 1, -2, 7, 8, 0, "........................" },
    { 8, 4, 1, -2, 7, 10, 0, "........................" },
    { 8, 4, 1, 0, 0, 3, 1, "....0..................." },
    { 8, 4, 1, 0, 0, 8, 1, "....0..................." },
    { 8, 4, 1, 0, 0, 10, 1, "....0..................." },
    { 8, 4, 1, 0, 2, 3, 3, "........................" },
    { 8, 4, 1, 0, 2, 8, 8, "........................" },
    { 8, 4, 1, 0, 2, 10, 10, "........................" },
    { 8, 4, 1, 0, 5, 3, 3, "........................" },
    { 8, 4, 1, 0, 5, 8, 8, "........................" },
    { 8, 4, 1, 0, 5, 10, 10, "........................" },
    { 8, 4, 1, 0, 7, 3, 3, "........................" },
    { 8, 4, 1, 0, 7, 8, 8, "........................" },
    { 8, 4, 1, 0, 7, 10, 10, "........................" },
    { 8, 4, 1, 3, 0, 3, 3, "........................" },
    { 8, 4, 1, 3, 0, 8, 4, "....3..................." },
    { 8, 4, 1, 3, 0, 10, 4, "....3..................." },
    { 8, 4, 1, 3, 2, 3, 2, "....1..................." },
    { 8, 4, 1, 3, 2, 8, 2, "....1..................." },
    { 8, 4, 1, 3, 2, 10, 2, "....1..................." },
    { 8, 4, 1, 3, 5, 3, 3, "........................" },
    { 8, 4, 1, 3, 5, 8, 8, "........................" },
    { 8, 4, 1, 3, 5, 10, 10, "........................" },
    { 8, 4, 1, 3, 7, 3, 3, "........................" },
    { 8, 4, 1, 3, 7, 8, 8, "........................" },
    { 8, 4, 1, 3, 7, 10, 10, "........................" },
    { 8, 4, 5, -2, 0, 3, 3, "....210................." },
    { 8, 4, 5, -2, 0, 8, 3, "....210................." },
    { 8, 4, 5, -2, 0, 10, 3, "....210................." },
    { 8, 4, 5, -2, 2, 3, 1, "....0..................." },
    { 8, 4, 5, -2, 2, 8, 1, "....0..................." },
    { 8, 4, 5, -2, 2, 10, 1, "....0..................." },
    { 8, 4, 5, -2, 5, 3, 3, "........................" },
    { 8, 4, 5, -2, 5, 8, 8, "........................" },
    { 8, 4, 5, -2, 5, 10, 10, "........................" },
    { 8, 4, 5, -2, 7, 3, 3, "........................" },
    { 8, 4, 5, -2, 7, 8, 8, "........................" },
    { 8, 4, 5, -2, 7, 10, 10, "........................" },
    { 8, 4, 5, 0, 0, 3, 3, "......210..............." },
    { 8, 4, 5, 0, 0, 8, 5, "....43210..............." },
    { 8, 4, 5, 0, 0, 10, 5, "....43210..............." },
    { 8, 4, 5, 0, 2, 3, 3, "....210................." },
    { 8, 4, 5, 0, 2, 8, 3, "....210................." },
    { 8, 4, 5, 0, 2, 10, 3, "....210................." },
    { 8, 4, 5, 0, 5, 3, 0, "........................" },
    { 8, 4, 5, 0, 5, 8, 0, "........................" },
    { 8, 4, 5, 0, 5, 10, 0, "........................" },
    { 8, 4, 5, 0, 7, 3, 3, "........................" },
    { 8, 4, 5, 0, 7, 8, 8, "........................" },
    { 8, 4, 5, 0, 7, 10, 10, "........................" },
    { 8, 4, 5, 3, 0, 3, 3, "........................" },
    { 8, 4, 5, 3, 0, 8, 8, "....76543..............." },
    { 8, 4, 5, 3, 0, 10, 8, "....76543..............." },
    { 8, 4, 5, 3, 2, 3, 3, ".......21..............." },
    { 8, 4, 5, 3, 2, 8, 6, "....54321..............." },
    { 8, 4, 5, 3, 2, 10, 6, "....54321..............." },
    { 8, 4, 5, 3, 5, 3, 3, "....210................." },
    { 8, 4, 5, 3, 5, 8, 3, "....210................." },
    { 8, 4, 5, 3, 5, 10, 3, "....210................." },
    { 8, 4, 5, 3, 7, 3, 1, "....0..................." },
    { 8, 4, 5, 3, 7, 8, 1, "....0..................." },
    { 8, 4, 5, 3, 7, 10, 1, "....0..................." },
    { 8, 4, 8, -2, 0, 3, 3, ".......210.............." },
    { 8, 4, 8, -2, 0, 8, 6, "....543210.............." },
    { 8, 4, 8, -2, 0, 10, 6, "....543210.............." },
    { 8, 4, 8, -2, 2, 3, 3, ".....210................" },
    { 8, 4, 8, -2, 2, 8, 4, "....3210................" },
    { 8, 4, 8, -2, 2, 10, 4, "....3210................" },
    { 8, 4, 8, -2, 5, 3, 1, "....0..................." },
    { 8, 4, 8, -2, 5, 8, 1, "....0..................." },
    { 8, 4, 8, -2, 5, 10, 1, "....0..................." },
    { 8, 4, 8, -2, 7, 3, 3, "........................" },
    { 8, 4, 8, -2, 7, 8, 8, "........................" },
    { 8, 4, 8, -2, 7, 10, 10, "........................" },
    { 8, 4, 8, 0, 0, 3, 3, ".........210............" },
    { 8, 4, 8, 0, 0, 8, 8, "....76543210............" },
    { 8, 4, 8, 0, 0, 10, 8, "....76543210............" },
    { 8, 4, 8, 0, 2, 3, 3, ".......210.............." },
    { 8, 4, 8, 0, 2, 8, 6, "....543210.............." },
    { 8, 4, 8, 0, 2, 10, 6, "....543210.............." },
    { 8, 4, 8, 0, 5, 3, 3, "....210................." },
    { 8, 4, 8, 0, 5, 8, 3, "....210................." },
    { 8, 4, 8, 0, 5, 10, 3, "....210................." },
    { 8, 4, 8, 0, 7, 3, 1, "....0..................." },
    { 8, 4, 8, 0, 7, 8, 1, "....0..................." },
    { 8, 4, 8, 0, 7, 10, 1, "....0..................." },
    { 8, 4, 8, 3, 0, 3, 3, "........................" },
    { 8, 4, 8, 3, 0, 8, 8, ".......76543............" },
    { 8, 4, 8, 3, 0, 10, 8, ".......76543............" },
    { 8, 4, 8, 3, 2, 3, 3, "..........21............" },
    { 8, 4, 8, 3, 2, 8, 6, ".......54321............" },
    { 8, 4, 8, 3, 2, 10, 6, ".......54321............" },
    { 8, 4, 8, 3, 5, 3, 3, ".......210.............." },
    { 8, 4, 8, 3, 5, 8, 3, ".......210.............." },
    { 8, 4, 8, 3, 5, 10, 3, ".......210.............." },
    { 8, 4, 8, 3, 7, 3, 1, ".......0................" },
    { 8, 4, 8, 3, 7, 8, 1, ".......0................" },
    { 8, 4, 8, 3, 7, 10, 1, ".......0................" },
    { 20, 0, 20, 0, 0, 20, 20, "jihgfedcba9876543210...." },
    { 20, 5, 15, 0, 0, 15, 15, ".....edcba9876543210...." },
    { 20, 12, 8, 0, 0, 8, 8, "............76543210...." },
    { 20, 19, 1, 0, 0, 1, 1, "...................0...." },
    { 20, 5, 15, 5, 0, 20, 20, ".....jihgfedcba98765...." },
    { 20, 12, 8, 12, 0, 20, 20, "............jihgfedc...." },
    { 20, 19, 1, 19, 0, 20, 20, "...................j...." },
    { 8, -5, 8, 0, 0, 8, 8, "210....................." },
    { 8, -2, 8, 0, 0, 8, 8, "543210.................." },
    { -8, 4, 1, -2, 0, 3, 0, "........................" },
    { -8, 4, 1, -2, 0, 8, 0, "........................" },
    { -8, 4, 1, -2, 0, 10, 0, "........................" },
    { -8, 4, 1, -2, 2, 3, 0, "........................" },
    { -8, 4, 1, -2, 2, 8, 0, "........................" },
    { -8, 4, 1, -2, 2, 10, 0, "........................" },
    { -8, 4, 1, -2, 5, 3, 0, "........................" },
    { -8, 4, 1, -2, 5, 8, 0, "........................" },
    { -8, 4, 1, -2, 5, 10, 0, "........................" },
    { -8, 4, 1, -2, 7, 3, 0, "........................" },
    { -8, 4, 1, -2, 7, 8, 0, "........................" },
    { -8, 4, 1, -2, 7, 10, 0, "........................" },
    { -8, 4, 1, 0, 0, 3, 3, "....2..................." },
    { -8, 4, 1, 0, 0, 8, 8, "....7..................." },
    { -8, 4, 1, 0, 0, 10, 10, "....9..................." },
    { -8, 4, 1, 0, 2, 3, 3, "........................" },
    { -8, 4, 1, 0, 2, 8, 8, "........................" },
    { -8, 4, 1, 0, 2, 10, 10, "........................" },
    { -8, 4, 1, 0, 5, 3, 3, "........................" },
    { -8, 4, 1, 0, 5, 8, 8, "........................" },
    { -8, 4, 1, 0, 5, 10, 10, "........................" },
    { -8, 4, 1, 0, 7, 3, 3, "........................" },
    { -8, 4, 1, 0, 7, 8, 8, "........................" },
    { -8, 4, 1, 0, 7, 10, 10, "........................" },
    { -8, 4, 1, 3, 0, 3, 3, "........................" },
    { -8, 4, 1, 3, 0, 8, 8, "....4..................." },
    { -8, 4, 1, 3, 0, 10, 10, "....6..................." },
    { -8, 4, 1, 3, 2, 3, 3, "....1..................." },
    { -8, 4, 1, 3, 2, 8, 8, "....6..................." },
    { -8, 4, 1, 3, 2, 10, 10, "....8..................." },
    { -8, 4, 1, 3, 5, 3, 3, "........................" },
    { -8, 4, 1, 3, 5, 8, 8, "........................" },
    { -8, 4, 1, 3, 5, 10, 10, "........................" },
    { -8, 4, 1, 3, 7, 3, 3, "........................" },
    { -8, 4, 1, 3, 7, 8, 8, "........................" },
    { -8, 4, 1, 3, 7, 10, 10, "........................" },
    { -8, 4, 5, -2, 0, 3, 3, "....012................." },
    { -8, 4, 5, -2, 0, 8, 8, "....567................." },
    { -8, 4, 5, -2, 0, 10, 10, "....789................." },
    { -8, 4, 5, -2, 2, 3, 3, "....2..................." },
    { -8, 4, 5, -2, 2, 8, 8, "....7..................." },
    { -8, 4, 5, -2, 2, 10, 10, "....9..................." },
    { -8, 4, 5, -2, 5, 3, 3, "........................" },
    { -8, 4, 5, -2, 5, 8, 8, "........................" },
    { -8, 4, 5, -2, 5, 10, 10, "........................" },
    { -8, 4, 5, -2, 7, 3, 3, "........................" },
    { -8, 4, 5, -2, 7, 8, 8, "........................" },
    { -8, 4, 5, -2, 7, 10, 10, "........................" },
    { -8, 4, 5, 0, 0, 3, 3, "......012..............." },
    { -8, 4, 5, 0, 0, 8, 8, "....34567..............." },
    { -8, 4, 5, 0, 0, 10, 10, "....56789..............." },
    { -8, 4, 5, 0, 2, 3, 3, "....012................." },
    { -8, 4, 5, 0, 2, 8, 8, "....567................." },
    { -8, 4, 5, 0, 2, 10, 10, "....789................." },
    { -8, 4, 5, 0, 5, 3, 3, "........................" },
    { -8, 4, 5, 0, 5, 8, 8, "........................" },
    { -8, 4, 5, 0, 5, 10, 10, "........................" },
    { -8, 4, 5, 0, 7, 3, 3, "........................" },
    { -8, 4, 5, 0, 7, 8, 8, "........................" },
    { -8, 4, 5, 0, 7, 10, 10, "........................" },
    { -8, 4, 5, 3, 0, 3, 3, "........................" },
    { -8, 4, 5, 3, 0, 8, 8, "....01234..............." },
    { -8, 4, 5, 3, 0, 10, 10, "....23456..............." },
    { -8, 4, 5, 3, 2, 3, 3, ".......01..............." },
    { -8, 4, 5, 3, 2, 8, 8, "....23456..............." },
    { -8, 4, 5, 3, 2, 10, 10, "....45678..............." },
    { -8, 4, 5, 3, 5, 3, 3, "....012................." },
    { -8, 4, 5, 3, 5, 8, 8, "....567................." },
    { -8, 4, 5, 3, 5, 10, 10, "....789................." },
    { -8, 4, 5, 3, 7, 3, 3, "....2..................." },
    { -8, 4, 5, 3, 7, 8, 8, "....7..................." },
    { -8, 4, 5, 3, 7, 10, 10, "....9..................." },
    { -8, 4, 8, -2, 0, 3, 3, ".......012.............." },
    { -8, 4, 8, -2, 0, 8, 8, "....234567.............." },
    { -8, 4, 8, -2, 0, 10, 10, "....456789.............." },
    { -8, 4, 8, -2, 2, 3, 3, ".....012................" },
    { -8, 4, 8, -2, 2, 8, 8, "....4567................" },
    { -8, 4, 8, -2, 2, 10, 10, "....6789................" },
    { -8, 4, 8, -2, 5, 3, 3, "....2..................." },
    { -8, 4, 8, -2, 5, 8, 8, "....7..................." },
    { -8, 4, 8, -2, 5, 10, 10, "....9..................." },
    { -8, 4, 8, -2, 7, 3, 3, "........................" },
    { -8, 4, 8, -2, 7, 8, 8, "........................" },
    { -8, 4, 8, -2, 7, 10, 10, "........................" },
    { -8, 4, 8, 0, 0, 3, 3, ".........012............" },
    { -8, 4, 8, 0, 0, 8, 8, "....01234567............" },
    { -8, 4, 8, 0, 0, 10, 10, "....23456789............" },
    { -8, 4, 8, 0, 2, 3, 3, ".......012.............." },
    { -8, 4, 8, 0, 2, 8, 8, "....234567.............." },
    { -8, 4, 8, 0, 2, 10, 10, "....456789.............." },
    { -8, 4, 8, 0, 5, 3, 3, "....012................." },
    { -8, 4, 8, 0, 5, 8, 8, "....567................." },
    { -8, 4, 8, 0, 5, 10, 10, "....789................." },
    { -8, 4, 8, 0, 7, 3, 3, "....2..................." },
    { -8, 4, 8, 0, 7, 8, 8, "....7..................." },
    { -8, 4, 8, 0, 7, 10, 10, "....9..................." },
    { -8, 4, 8, 3, 0, 3, 3, "........................" },
    { -8, 4, 8, 3, 0, 8, 8, ".......01234............" },
    { -8, 4, 8, 3, 0, 10, 10, ".....0123456............" },
    { -8, 4, 8, 3, 2, 3, 3, "..........01............" },
    { -8, 4, 8, 3, 2, 8, 8, ".....0123456............" },
    { -8, 4, 8, 3, 2, 10, 10, "....12345678............" },
    { -8, 4, 8, 3, 5, 3, 3, ".......012.............." },
    { -8, 4, 8, 3, 5, 8, 8, "....234567.............." },
    { -8, 4, 8, 3, 5, 10, 10, "....456789.............." },
    { -8, 4, 8, 3, 7, 3, 3, ".....012................" },
    { -8, 4, 8, 3, 7, 8, 8, "....4567................" },
    { -8, 4, 8, 3, 7, 10, 10, "....6789................" },
    { -20, 0, 20, 0, 0, 20, 20, "0123456789abcdefghij...." },
    { -20, 5, 15, 0, 0, 15, 15, ".....0123456789abcde...." },
    { -20, 12, 8, 0, 0, 8, 8, "............01234567...." },
    { -20, 19, 1, 0, 0, 1, 1, "...................0...." },
    { -20, 5, 15, 5, 0, 20, 20, ".....0123456789abcde...." },
    { -20, 12, 8, 12, 0, 20, 20, "............01234567...." },
    { -20, 19, 1, 19, 0, 20, 20, "...................0...." },
    { -8, -5, 8, 0, 0, 8, 8, "567....................." },
    { -8, -2, 8, 0, 0, 8, 8, "234567.................." },
};

static void
Test_SetDIBitsToDevice_Scans(void)
{
    static const char Digits[] = "0123456789abcdefghij";
    static DWORD Source[64 * 4];
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), 4, -24, 1, 32, BI_RGB}};
    char Rows[25];
    HBITMAP hbmp;
    DWORD *Bits;
    HGDIOBJ hOld;
    HDC hdc;
    int i, j, Ret;

    for (i = 0; i < 64 * 4; i++)
        Source[i] = i / 4;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    ok(hdc != NULL && hbmp != NULL, "no DIB section\n");
    if (!hdc || !hbmp)
        return;
    hOld = SelectObject(hdc, hbmp);

    for (i = 0; i < _countof(ScanCases); i++)
    {
        memset(Bits, 0xff, 24 * 4 * sizeof(DWORD));
        GdiFlush();
        bmi.bmiHeader.biHeight = ScanCases[i].Height;
        Ret = SetDIBitsToDevice(hdc, 0, ScanCases[i].YDest, 4, ScanCases[i].cy, 0, ScanCases[i].YSrc,
                                ScanCases[i].StartScan, ScanCases[i].ScanLines, Source, &bmi, DIB_RGB_COLORS);
        GdiFlush();

        for (j = 0; j < 24; j++)
        {
            DWORD Pixel = Bits[j * 4] & 0x00ffffff;

            Rows[j] = (Pixel == 0x00ffffff) ? '.' : (Pixel < 20 ? Digits[Pixel] : '?');
        }
        Rows[24] = 0;

        ok(Ret == ScanCases[i].Ret && !strcmp(Rows, ScanCases[i].Rows),
           "h=%d y=%d cy=%d sy=%d start=%d lines=%d: %d %s, expected %d %s\n", ScanCases[i].Height, ScanCases[i].YDest,
           ScanCases[i].cy, ScanCases[i].YSrc, ScanCases[i].StartScan, ScanCases[i].ScanLines, Ret, Rows,
           ScanCases[i].Ret, ScanCases[i].Rows);
    }

    SelectObject(hdc, hOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}

/* Images of 10000 lines, more than 6000 lines passed or skipped. Row i of the buffer holds the value i; First and Last
   are the destination rows drawn (-1: none), Value is the row of the buffer that First shows and Step the direction in
   which it counts. Measured on Windows 10 */
static const struct
{
    int Height, YDest, YSrc, StartScan, ScanLines, Ret, First, Last, Value, Step;
} TallCases[] =
{
    {  10000,  0,    0,    0, 10000,   100,  0,  99,   99, -1 },
    {  10000, 10, 9880,    0, 10000,  9980, 10, 109, 9979, -1 },
    {  10000,  0,    0, 9960,   100,   100, -1,  -1,    0,  0 },
    {  10000,  0, 9960, 9960,    40,    40, 60,  99,   39, -1 },
    {  10000,  0, 6001, 6001,   100,   100,  0,  99,   99, -1 },
    { -10000,  0,    0,    0, 10000, 10000,  0,  99, 9900,  1 },
    { -10000, 10, 9880,    0, 10000, 10000, 10, 109,   20,  1 },
    { -10000,  0,    0, 9960,   100,   100, -1,  -1,    0,  0 },
    { -10000,  0, 9960, 9960,    40,    40, 60,  99,    0,  1 },
    { -10000,  0, 6001, 6001,   100,   100,  0,  99,    0,  1 },
};

/* What an information DC returns, which is what a memory DC does for a rectangle of no width */
static const struct
{
    int Height, YSrc, StartScan, ScanLines, Ret;
} ReturnCases[] =
{
    {   8,  -2,   0,   8,   3 },
    {   8,  -2,   5,   8,   8 },
    {   8,   0,   0,   8,   5 },
    {   8,   0,   1,  20,   4 },
    {   8,   0,   5,   8,   0 },
    {   8,   3,   5,   8,   3 },
    {   8,   7,   1,   8,   7 },
    {  -8,   0,   0,  20,  20 },
    { 335, 100,   1, 335, 104 },
    { 335, 400,   0, 335, 335 },
};

static void
Test_SetDIBitsToDevice_Tall(void)
{
    BITMAPINFO bmiDst = {{sizeof(BITMAPINFOHEADER), 8, -120, 1, 32, BI_RGB}};
    BITMAPINFO bmi = {{sizeof(BITMAPINFOHEADER), 8, 10000, 1, 24, BI_RGB}};
    HBITMAP hbmp;
    DWORD *Bits;
    BYTE *Source;
    HGDIOBJ hOld;
    HDC hdc, hic;
    int i, x, y, Ret;

    Source = HeapAlloc(GetProcessHeap(), 0, 10000 * 8 * 3);
    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmiDst, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    hic = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    ok(Source && hdc && hbmp && hic, "no buffer, DIB section or information DC\n");
    if (!Source || !hdc || !hbmp || !hic)
        return;
    hOld = SelectObject(hdc, hbmp);

    for (y = 0; y < 10000; y++)
    {
        for (x = 0; x < 8; x++)
        {
            Source[(y * 8 + x) * 3 + 0] = y & 0xff;
            Source[(y * 8 + x) * 3 + 1] = y >> 8;
            Source[(y * 8 + x) * 3 + 2] = 0;
        }
    }

    for (i = 0; i < _countof(TallCases); i++)
    {
        int First = -1, Last = -1, Wrong = 0;

        memset(Bits, 0xff, 8 * 120 * sizeof(DWORD));
        GdiFlush();
        bmi.bmiHeader.biHeight = TallCases[i].Height;
        Ret = SetDIBitsToDevice(hdc, 0, TallCases[i].YDest, 8, 100, 0, TallCases[i].YSrc, TallCases[i].StartScan,
                                TallCases[i].ScanLines, Source, &bmi, DIB_RGB_COLORS);
        GdiFlush();

        for (y = 0; y < 120; y++)
        {
            DWORD Pixel = Bits[y * 8] & 0x00ffffff;

            if (Pixel == 0x00ffffff)
                continue;
            if (First < 0)
                First = y;
            Last = y;
            if (Pixel != (DWORD)(TallCases[i].Value + (y - First) * TallCases[i].Step))
                Wrong++;
        }

        ok(Ret == TallCases[i].Ret && First == TallCases[i].First && Last == TallCases[i].Last && !Wrong,
           "tall case %d: returned %d, rows %d..%d, %d wrong\n", i, Ret, First, Last, Wrong);
    }

    for (i = 0; i < _countof(ReturnCases); i++)
    {
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biHeight = ReturnCases[i].Height;
        Ret = SetDIBitsToDevice(hic, 0, 0, 8, 5, 0, ReturnCases[i].YSrc, ReturnCases[i].StartScan,
                                ReturnCases[i].ScanLines, Source, &bmi, DIB_RGB_COLORS);
        ok(Ret == ReturnCases[i].Ret, "information DC case %d: returned %d\n", i, Ret);
        Ret = SetDIBitsToDevice(hdc, 0, 0, 0, 5, 0, ReturnCases[i].YSrc, ReturnCases[i].StartScan,
                                ReturnCases[i].ScanLines, Source, &bmi, DIB_RGB_COLORS);
        ok(Ret == ReturnCases[i].Ret, "width 0 case %d: returned %d\n", i, Ret);
    }

    /* The size the header gives for the image does not limit a top-down one */
    bmi.bmiHeader.biHeight = -20;
    bmi.bmiHeader.biSizeImage = 4;
    Ret = SetDIBitsToDevice(hdc, 0, 0, 8, 10, 0, 0, 0, 20, Source, &bmi, DIB_RGB_COLORS);
    ok(Ret == 20, "small biSizeImage: returned %d\n", Ret);

    DeleteDC(hic);
    SelectObject(hdc, hOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
    HeapFree(GetProcessHeap(), 0, Source);
}

START_TEST(SetDIBitsToDevice)
{
    Test_SetDIBitsToDevice_RleBounds();
    ok(GdiToolsInit(), "GdiToolsInit failed\n");

    Test_SetDIBitsToDevice_Params();
    Test_SetDIBitsToDevice();
    Test_SetDIBitsToDevice_Scans();
    Test_SetDIBitsToDevice_Tall();
}
