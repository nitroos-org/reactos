/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for NtGdiOpenDCW: the DC type
 */

#include "../win32nt.h"

/* An information DC (CreateIC) takes the DIB calls like a memory DC does: the same results, nothing is drawn
   (measured on Windows 10, 64-bit and 32-bit programs) */
static void
Test_InfoDC(void)
{
    HDC hdcScreen = GetDC(NULL);
    HDC hdcIC = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, 8, 8);
    HBITMAP hbmNew;
    BITMAP bm;
    struct { BITMAPINFOHEADER h; RGBQUAD c[256]; } bi;
    static BYTE abBits[16 * 8 * 4];
    static BYTE abOut[16 * 8 * 4];
    UINT i;

    ASSERT(hdcIC);
    ASSERT(hbm);
    for (i = 0; i < sizeof(abBits); i++)
        abBits[i] = (BYTE)i;

    /* Reading a bitmap: the header query and the data */
    ZeroMemory(&bi, sizeof(bi));
    bi.h.biSize = sizeof(BITMAPINFOHEADER);
    ok(GetDIBits(hdcIC, hbm, 0, 8, NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 1, "GetDIBits query on an information DC\n");
    ok(bi.h.biBitCount == 32 && bi.h.biWidth == 8 && bi.h.biHeight == 8, "query: %u bpp %ld x %ld\n",
       bi.h.biBitCount, bi.h.biWidth, bi.h.biHeight);
    bi.h.biBitCount = 32;
    bi.h.biCompression = BI_RGB;
    ok(GetDIBits(hdcIC, hbm, 0, 8, abOut, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 8, "GetDIBits data on an information DC\n");
    ZeroMemory(&bi, sizeof(bi));
    bi.h.biSize = sizeof(BITMAPINFOHEADER);
    ok(NtGdiGetDIBitsInternal(hdcIC, hbm, 0, 8, NULL, (PBITMAPINFO)&bi, DIB_RGB_COLORS, 0,
                              sizeof(BITMAPINFOHEADER) + 1024) == 1, "raw GetDIBits query on an information DC\n");
    bi.h.biBitCount = 32;
    bi.h.biCompression = BI_RGB;
    bi.h.biWidth = 8;
    bi.h.biHeight = 8;
    bi.h.biPlanes = 1;
    ok(NtGdiGetDIBitsInternal(hdcIC, hbm, 0, 8, abOut, (PBITMAPINFO)&bi, DIB_RGB_COLORS, sizeof(abOut),
                              sizeof(BITMAPINFOHEADER) + 1024) == 8, "raw GetDIBits data on an information DC\n");

    /* Writing: the line count comes back, nothing is drawn */
    ZeroMemory(&bi, sizeof(bi));
    bi.h.biSize = sizeof(BITMAPINFOHEADER);
    bi.h.biWidth = 8;
    bi.h.biHeight = 16;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = 32;
    ok(SetDIBitsToDevice(hdcIC, 0, 0, 8, 16, 0, 0, 0, 8, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 8, "SetDIBitsToDevice 8\n");
    ok(SetDIBitsToDevice(hdcIC, 0, 0, 8, 16, 0, 0, 0, 4, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 4, "SetDIBitsToDevice 4\n");
    ok(SetDIBitsToDevice(hdcIC, 0, 0, 8, 16, 0, 0, 0, 16, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 16, "SetDIBitsToDevice 16\n");
    ok(StretchDIBits(hdcIC, 0, 0, 8, 16, 0, 0, 8, 16, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS, SRCCOPY) == 16, "StretchDIBits 16\n");
    ok(SetDIBits(hdcIC, hbm, 0, 8, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS) == 8, "SetDIBits 8\n");

    /* A bitmap made with an information DC has the format of the display */
    for (i = 0; i < 3; i++)
    {
        static const WORD awBpp[] = { 1, 8, 24 };

        ZeroMemory(&bi, sizeof(bi));
        bi.h.biSize = sizeof(BITMAPINFOHEADER);
        bi.h.biWidth = 8;
        bi.h.biHeight = 8;
        bi.h.biPlanes = 1;
        bi.h.biBitCount = awBpp[i];
        hbmNew = CreateDIBitmap(hdcIC, &bi.h, CBM_INIT, abBits, (BITMAPINFO *)&bi, DIB_RGB_COLORS);
        ok(hbmNew != NULL, "CreateDIBitmap %u bpp on an information DC\n", awBpp[i]);
        if (hbmNew)
        {
            ZeroMemory(&bm, sizeof(bm));
            ok(GetObjectW(hbmNew, sizeof(bm), &bm) == sizeof(bm), "GetObject\n");
            ok(bm.bmWidth == 8 && bm.bmHeight == 8 && bm.bmBitsPixel == 32 && bm.bmPlanes == 1,
               "%u bpp: %ld x %ld, %u bpp, %u planes\n", awBpp[i], bm.bmWidth, bm.bmHeight, bm.bmBitsPixel, bm.bmPlanes);
            DeleteObject(hbmNew);
        }
    }

    DeleteObject(hbm);
    DeleteDC(hdcIC);
    ReleaseDC(NULL, hdcScreen);
}

START_TEST(NtGdiOpenDCW)
{
    /* Windows 10: a type other than display (0), memory (1) or information (2) gives no DC and leaves the last error alone */
    static const ULONG aiBadType[] = { 3, 4, 5, 0x10, 0x7fffffff, 0x80000000, 0xffffffff };
    HDC hdc;
    UINT i;
    HBITMAP hbmp = CreateBitmap(4, 4, 1, 32, NULL);

    ASSERT(hbmp);

    for (i = 0; i < _countof(aiBadType); i++)
    {
        SetLastError(0xdeadbeef);
        hdc = NtGdiOpenDCW(NULL, NULL, NULL, aiBadType[i], TRUE, NULL, NULL);
        ok(hdc == NULL, "iType 0x%lx: got a DC\n", aiBadType[i]);
        ok(GetLastError() == 0xdeadbeef, "iType 0x%lx: last error %lu\n", aiBadType[i], GetLastError());
        if (hdc)
            DeleteDC(hdc);
    }

    /* The three types still open: display DC and memory DC as on Windows 10, and an information DC */
    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 0, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 0: no DC\n");
    if (hdc)
    {
        ok(GetObjectType(hdc) == OBJ_DC, "iType 0: object type %lu\n", GetObjectType(hdc));
        ok(SelectObject(hdc, hbmp) == NULL, "iType 0: a bitmap was selected\n");
        DeleteDC(hdc);
    }

    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 1, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 1: no DC\n");
    if (hdc)
    {
        ok(GetObjectType(hdc) == OBJ_MEMDC, "iType 1: object type %lu\n", GetObjectType(hdc));
#ifdef _WIN64
        /* Windows 10 x64 takes a bitmap into it. A 32-bit program under WoW64 gets NULL from the Windows stub
           for this raw call (last error 0x3e6): a property of that stub, not asserted here */
        ok(SelectObject(hdc, hbmp) != NULL, "iType 1: no bitmap could be selected\n");
#endif
        DeleteDC(hdc);
    }

    hdc = NtGdiOpenDCW(NULL, NULL, NULL, 2, TRUE, NULL, NULL);
    ok(hdc != NULL, "iType 2: no DC\n");
    if (hdc)
    {
        ok(GetObjectType(hdc) == OBJ_DC, "iType 2: object type %lu\n", GetObjectType(hdc));
        ok(SelectObject(hdc, hbmp) == NULL, "iType 2: a bitmap was selected\n");
        DeleteDC(hdc);
    }

    DeleteObject(hbmp);

    Test_InfoDC();
}
