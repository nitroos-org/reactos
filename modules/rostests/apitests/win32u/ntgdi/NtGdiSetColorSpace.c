/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for NtGdiSetColorSpace, NtGdiDeleteColorSpace and NtGdiExtGetObjectW of a colour space
 */

#include "../win32nt.h"

START_TEST(NtGdiSetColorSpace)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HGDIOBJ hStock = GetStockObject(20);
    HPEN hpen = CreatePen(PS_SOLID, 1, 0);
    LOGCOLORSPACEW lcs, lcsRead;
    HCOLORSPACE hcs;
    BOOL ret;

    ASSERT(hdc);
    TEST(hStock != NULL);
    TEST(GDI_HANDLE_GET_TYPE(hStock) == GDILoObjType_LO_ICMLCS_TYPE);
    TEST(GetCurrentObject(hdc, OBJ_COLORSPACE) == hStock);

    ZeroMemory(&lcs, sizeof(lcs));
    lcs.lcsSignature = LCS_SIGNATURE;
    lcs.lcsVersion = 0x400;
    lcs.lcsSize = sizeof(lcs);
    lcs.lcsCSType = LCS_CALIBRATED_RGB;
    lcs.lcsIntent = LCS_GM_BUSINESS;
    lcs.lcsGammaRed = 0x10000;
    hcs = CreateColorSpaceW(&lcs);
    ASSERT(hcs);

    /* Selecting */
    SetLastError(0xdeadbeef);
    TEST(NtGdiSetColorSpace(hdc, hcs) == TRUE);
    TEST(GetColorSpace(hdc) == hcs);
    TEST(NtGdiSetColorSpace(hdc, hcs) == TRUE);
    TEST(NtGdiSetColorSpace(hdc, hStock) == TRUE);
    TEST(GetColorSpace(hdc) == hStock);

    /* Not a colour space, not a DC (the last error is set by gdi32 SetColorSpace on Windows, not by these calls) */
    ret = NtGdiSetColorSpace(hdc, NULL);
    TEST(ret == FALSE);
    ret = NtGdiSetColorSpace(hdc, (HCOLORSPACE)hpen);
    TEST(ret == FALSE);
    ret = NtGdiSetColorSpace(NULL, hcs);
    TEST(ret == FALSE);
    TEST(GetColorSpace(hdc) == hStock);

    /* Deleting */
    TEST(NtGdiDeleteColorSpace(hStock) == TRUE);
    TEST(GDI_HANDLE_GET_TYPE(GetStockObject(20)) == GDILoObjType_LO_ICMLCS_TYPE);
    NtGdiSetColorSpace(hdc, hcs);
    TEST(NtGdiDeleteColorSpace(hcs) == FALSE);
    TEST(GetColorSpace(hdc) == hcs);
    NtGdiSetColorSpace(hdc, hStock);
    TEST(NtGdiDeleteColorSpace(hcs) == TRUE);
    TEST(NtGdiDeleteColorSpace(hcs) == FALSE);

    /* The structure */
    hcs = CreateColorSpaceW(&lcs);
    FillMemory(&lcsRead, sizeof(lcsRead), 0xcc);
    TEST(NtGdiExtGetObjectW(hcs, sizeof(lcsRead), &lcsRead) == sizeof(lcsRead));
    TEST(lcsRead.lcsSignature == LCS_SIGNATURE);
    TEST(lcsRead.lcsIntent == LCS_GM_BUSINESS);
    TEST(lcsRead.lcsGammaRed == 0x10000);
    TEST(NtGdiExtGetObjectW(hcs, sizeof(lcsRead) - 1, &lcsRead) == 0);
    TEST(NtGdiExtGetObjectW(hStock, sizeof(lcsRead), &lcsRead) == sizeof(lcsRead));
    TEST(lcsRead.lcsCSType == LCS_sRGB);
    DeleteColorSpace(hcs);

    DeleteObject(hpen);
    DeleteDC(hdc);
}
