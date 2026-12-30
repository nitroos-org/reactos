/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtGdiMakeInfoDC is for a DC of a printer only: other DCs are refused and keep working
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"

#define BM_SIZE 16
#define COLOR   RGB(0x12, 0x34, 0x56)

/* Each DC is asked for the information state first. One that is accepted is not used any further */
static BOOL IsRefused(HDC hdc, PCSTR What)
{
    BOOL Ret = NtGdiMakeInfoDC(hdc, TRUE);

    ok(Ret == FALSE, "%s: the DC was accepted\n", What);
    if (Ret)
        return FALSE;
    ok(NtGdiMakeInfoDC(hdc, FALSE) == FALSE, "%s: a DC that is not in the information state was accepted\n", What);
    return TRUE;
}

static HBITMAP CreateTestBitmap(void)
{
    BITMAPINFO bmi;
    PVOID Bits;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = BM_SIZE;
    bmi.bmiHeader.biHeight = BM_SIZE;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
}

static void Test_MemoryDC(void)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateTestBitmap();
    HGDIOBJ hbmOld;

    ok(hdc != NULL && hbm != NULL, "No memory DC or bitmap\n");
    if (!hdc || !hbm)
        goto Done;
    hbmOld = SelectObject(hdc, hbm);
    ok(hbmOld != NULL, "SelectObject failed\n");
    if (IsRefused(hdc, "memory DC"))
    {
        ok(GetCurrentObject(hdc, OBJ_BITMAP) == hbm, "The bitmap is not selected any more\n");
        ok(SetPixel(hdc, 3, 3, COLOR) == COLOR, "SetPixel failed\n");
        ok(GetPixel(hdc, 3, 3) == COLOR, "Pixel is 0x%lx\n", GetPixel(hdc, 3, 3));
        ok(SelectObject(hdc, hbmOld) == hbm, "The bitmap was not deselected\n");
        /* and can be selected again */
        ok(SelectObject(hdc, hbm) == hbmOld, "The bitmap was not selected again\n");
        ok(GetPixel(hdc, 3, 3) == COLOR, "Pixel is 0x%lx\n", GetPixel(hdc, 3, 3));
        SelectObject(hdc, hbmOld);
    }
Done:
    if (hdc)
        DeleteDC(hdc);
    if (hbm)
        ok(DeleteObject(hbm), "DeleteObject failed\n");
}

static void Test_MetafileDC(void)
{
    HDC hdcMeta = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateTestBitmap();
    HENHMETAFILE hemf;
    HGDIOBJ hbmOld;
    HBRUSH hbr = NULL;
    RECT rc = { 0, 0, BM_SIZE, BM_SIZE };

    ok(hdcMeta != NULL && hdc != NULL && hbm != NULL, "No metafile DC, memory DC or bitmap\n");
    if (!hdcMeta || !hdc || !hbm)
        goto Done;
    if (!IsRefused(hdcMeta, "metafile DC"))
        goto Done;

    hbr = CreateSolidBrush(COLOR);
    ok(FillRect(hdcMeta, &rc, hbr), "FillRect failed\n");
    hemf = CloseEnhMetaFile(hdcMeta);
    hdcMeta = NULL;
    ok(hemf != NULL, "CloseEnhMetaFile failed\n");
    if (hemf)
    {
        hbmOld = SelectObject(hdc, hbm);
        ok(PlayEnhMetaFile(hdc, hemf, &rc), "PlayEnhMetaFile failed\n");
        ok(GetPixel(hdc, 3, 3) == COLOR, "Pixel is 0x%lx\n", GetPixel(hdc, 3, 3));
        SelectObject(hdc, hbmOld);
        DeleteEnhMetaFile(hemf);
    }
Done:
    if (hdcMeta)
        DeleteEnhMetaFile(CloseEnhMetaFile(hdcMeta));
    if (hbr)
        DeleteObject(hbr);
    if (hdc)
        DeleteDC(hdc);
    if (hbm)
        DeleteObject(hbm);
}

/* An information context and a DC of the display itself: nothing is drawn through them */
static void Test_DisplayContext(HDC hdc, PCSTR What)
{
    int Width;
    HGDIOBJ hOld;

    ok(hdc != NULL, "%s: not created\n", What);
    if (!hdc)
        return;
    Width = GetDeviceCaps(hdc, HORZRES);
    if (IsRefused(hdc, What))
    {
        ok(GetDeviceCaps(hdc, HORZRES) == Width, "%s: width %d, was %d\n", What, GetDeviceCaps(hdc, HORZRES), Width);
        hOld = SelectObject(hdc, GetStockObject(BLACK_PEN));
        ok(hOld != NULL, "%s: SelectObject failed\n", What);
        SelectObject(hdc, hOld);
    }
    DeleteDC(hdc);
}

START_TEST(NtGdiMakeInfoDC)
{
    ok(NtGdiMakeInfoDC(NULL, TRUE) == FALSE, "No DC was accepted\n");
    ok(NtGdiMakeInfoDC(NULL, FALSE) == FALSE, "No DC was accepted\n");
    Test_MemoryDC();
    Test_MetafileDC();
    Test_DisplayContext(CreateICW(L"DISPLAY", NULL, NULL, NULL), "information context");
    Test_DisplayContext(CreateDCW(L"DISPLAY", NULL, NULL, NULL), "display DC");
}
