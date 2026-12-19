/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         The stock colour space, the colour space of a DC, GetLogColorSpace (every cell measured on
 *                  Windows 10, 64-bit and 32-bit programs alike)
 */

#ifdef PROBE
#include <windows.h>
#include <stdio.h>
#define ok(c, ...) do { printf("%s %s: ", (c) ? "ok  " : "FAIL", #c); printf(__VA_ARGS__); } while (0)
#define START_TEST(n) int main(void)
#define ok_err(e) ok(GetLastError() == (e), "line %d last error %lu\n", __LINE__, GetLastError())
#else
#include "precomp.h"
#endif

#ifndef ERROR_INVALID_COLORSPACE
#define ERROR_INVALID_COLORSPACE 2017
#endif

static const WCHAR g_wszSrgb[] = L"C:\\Windows\\system32\\spool\\drivers\\color\\sRGB Color Space Profile.icm";

static
HCOLORSPACE
CreateCalibrated(LOGCOLORSPACEW *plcs)
{
    ZeroMemory(plcs, sizeof(*plcs));
    plcs->lcsSignature = LCS_SIGNATURE;
    plcs->lcsVersion = 0x400;
    plcs->lcsSize = sizeof(*plcs);
    plcs->lcsCSType = LCS_CALIBRATED_RGB;
    plcs->lcsIntent = LCS_GM_BUSINESS;
    plcs->lcsGammaRed = 0x10000;
    plcs->lcsGammaGreen = 0x20000;
    plcs->lcsGammaBlue = 0x30000;
    plcs->lcsEndpoints.ciexyzRed.ciexyzX = 7;
    return CreateColorSpaceW(plcs);
}

static
void
Test_StockObject(void)
{
    HGDIOBJ hStock = GetStockObject(20);
    LOGCOLORSPACEW lcs;
    LOGCOLORSPACEA lcsa;
    BYTE ab[800];
    DWORD i;
    BOOL ret;

    ok(hStock != NULL, "no stock object 20\n");
    ok(GetObjectType(hStock) == OBJ_COLORSPACE, "type %lu\n", GetObjectType(hStock));
    ok(GetStockObject(20) == hStock, "not stable\n");

    /* Deleting it succeeds and changes nothing */
    SetLastError(0xdeadbeef);
    ok(DeleteObject(hStock) == TRUE, "DeleteObject\n");
    ok(DeleteColorSpace((HCOLORSPACE)hStock) == TRUE, "DeleteColorSpace\n");
    ok(GetObjectType(hStock) == OBJ_COLORSPACE, "gone\n");

    /* The whole LOGCOLORSPACEW through GetObject, nothing less */
    FillMemory(ab, sizeof(ab), 0xcc);
    ok(GetObjectW(hStock, sizeof(lcs) - 1, ab) == 0, "short buffer\n");
    ok(GetObjectW(hStock, sizeof(lcs), NULL) == 0, "NULL buffer\n");
    ok(GetObjectW(hStock, 0, NULL) == 0, "size 0\n");
    ok(GetObjectW(hStock, sizeof(lcs), ab) == (int)sizeof(lcs), "GetObject\n");
    ok(GetObjectW(hStock, sizeof(ab), ab) == (int)sizeof(lcs), "GetObject, big buffer\n");
    ok(ab[sizeof(lcs)] == 0xcc, "wrote behind the structure\n");

    /* sRGB */
    FillMemory(&lcs, sizeof(lcs), 0xcc);
    ret = GetLogColorSpaceW((HCOLORSPACE)hStock, &lcs, sizeof(lcs));
    ok(ret == TRUE, "GetLogColorSpaceW\n");
    ok(lcs.lcsSignature == LCS_SIGNATURE, "signature %lx\n", lcs.lcsSignature);
    ok(lcs.lcsVersion == 0x400, "version %lx\n", lcs.lcsVersion);
    ok(lcs.lcsSize == sizeof(LOGCOLORSPACEW), "size %lu\n", lcs.lcsSize);
    ok(lcs.lcsCSType == LCS_sRGB, "type %lx\n", lcs.lcsCSType);
    ok(lcs.lcsIntent == LCS_GM_IMAGES, "intent %lx\n", lcs.lcsIntent);
    ok(lcs.lcsGammaRed == 0x23333, "gamma red %lx\n", lcs.lcsGammaRed);
    ok(lcs.lcsGammaGreen == 0x23333, "gamma green %lx\n", lcs.lcsGammaGreen);
    ok(lcs.lcsGammaBlue == 0x23333, "gamma blue %lx\n", lcs.lcsGammaBlue);
    ok(lcs.lcsEndpoints.ciexyzRed.ciexyzX == 0x6b91, "red X %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzRed.ciexyzX);
    ok(lcs.lcsEndpoints.ciexyzRed.ciexyzY == 0x3db8, "red Y %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzRed.ciexyzY);
    ok(lcs.lcsEndpoints.ciexyzRed.ciexyzZ == 0x70e, "red Z %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzRed.ciexyzZ);
    ok(lcs.lcsEndpoints.ciexyzGreen.ciexyzX == 0x5793, "green X %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzGreen.ciexyzX);
    ok(lcs.lcsEndpoints.ciexyzGreen.ciexyzY == 0xa9ba, "green Y %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzGreen.ciexyzY);
    ok(lcs.lcsEndpoints.ciexyzGreen.ciexyzZ == 0x1bf4, "green Z %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzGreen.ciexyzZ);
    ok(lcs.lcsEndpoints.ciexyzBlue.ciexyzX == 0x38aa, "blue X %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzBlue.ciexyzX);
    ok(lcs.lcsEndpoints.ciexyzBlue.ciexyzY == 0x188e, "blue Y %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzBlue.ciexyzY);
    ok(lcs.lcsEndpoints.ciexyzBlue.ciexyzZ == 0x12888, "blue Z %lx\n", (DWORD)lcs.lcsEndpoints.ciexyzBlue.ciexyzZ);
    ok(lstrcmpW(lcs.lcsFilename, g_wszSrgb) == 0, "file name\n");
    for (i = lstrlenW(lcs.lcsFilename); i < MAX_PATH; i++)
        if (lcs.lcsFilename[i]) break;
    ok(i == MAX_PATH, "the file name is not zero filled\n");

    /* The sizes: W needs 588 (sizeof LOGCOLORSPACEW), A needs 328 (sizeof LOGCOLORSPACEA) */
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)hStock, &lcs, sizeof(lcs) - 1) == FALSE, "W 587\n");
    ok_err(ERROR_INSUFFICIENT_BUFFER);
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)hStock, &lcs, 0) == FALSE, "W 0\n");
    ok_err(ERROR_INSUFFICIENT_BUFFER);
    ok(GetLogColorSpaceW((HCOLORSPACE)hStock, &lcs, sizeof(lcs) + 100) == TRUE, "W 688\n");
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceA((HCOLORSPACE)hStock, &lcsa, sizeof(lcsa) - 1) == FALSE, "A 327\n");
    ok_err(ERROR_INSUFFICIENT_BUFFER);
    FillMemory(&lcsa, sizeof(lcsa), 0xcc);
    ok(GetLogColorSpaceA((HCOLORSPACE)hStock, &lcsa, sizeof(lcsa)) == TRUE, "A 328\n");
    ok(lcsa.lcsSignature == LCS_SIGNATURE, "A signature\n");
    ok(lcsa.lcsSize == sizeof(LOGCOLORSPACEA), "A size %lu\n", lcsa.lcsSize);
    ok(lcsa.lcsCSType == LCS_sRGB, "A type\n");
    ok(lcsa.lcsIntent == LCS_GM_IMAGES, "A intent\n");
    ok(lcsa.lcsGammaRed == 0x23333, "A gamma\n");
    ok(strcmp(lcsa.lcsFilename, "C:\\Windows\\system32\\spool\\drivers\\color\\sRGB Color Space Profile.icm") == 0,
       "A file name\n");

    /* What is no colour space fails with ERROR_INVALID_PARAMETER, a missing buffer like a short one */
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)hStock, NULL, sizeof(lcs)) == FALSE, "NULL buffer\n");
    ok_err(ERROR_INSUFFICIENT_BUFFER);
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW(NULL, &lcs, sizeof(lcs)) == FALSE, "NULL handle\n");
    ok_err(ERROR_INVALID_PARAMETER);
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)GetStockObject(BLACK_PEN), &lcs, sizeof(lcs)) == FALSE, "pen\n");
    ok_err(ERROR_INVALID_PARAMETER);
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)(ULONG_PTR)0x12345, &lcs, sizeof(lcs)) == FALSE, "garbage\n");
    ok_err(ERROR_INVALID_PARAMETER);

    /* A buffer that cannot be written */
    SetLastError(0xdeadbeef);
    ok(GetLogColorSpaceW((HCOLORSPACE)hStock, (LPLOGCOLORSPACEW)(ULONG_PTR)0x10, sizeof(lcs)) == FALSE, "bad pointer\n");
    ok_err(ERROR_INVALID_PARAMETER);
}

static
void
Test_DefaultOfDCs(void)
{
    HGDIOBJ hStock = GetStockObject(20);
    HDC hdcScr = GetDC(NULL), hdc;
    HDC hdcMem = CreateCompatibleDC(hdcScr);

    ok(GetColorSpace(hdcMem) == (HCOLORSPACE)hStock, "memory DC\n");
    ok(GetCurrentObject(hdcMem, OBJ_COLORSPACE) == hStock, "memory DC, GetCurrentObject\n");
    ok(GetColorSpace(hdcScr) == (HCOLORSPACE)hStock, "window DC\n");
    ok(GetCurrentObject(hdcScr, OBJ_COLORSPACE) == hStock, "window DC, GetCurrentObject\n");
    hdc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "CreateDC\n");
    DeleteDC(hdc);
    hdc = CreateICA("DISPLAY", NULL, NULL, NULL);
    ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "CreateIC\n");
    DeleteDC(hdc);

    /* Not a DC: NULL with ERROR_INVALID_PARAMETER */
    SetLastError(0xdeadbeef);
    ok(GetColorSpace(NULL) == NULL, "GetColorSpace(NULL)\n");
    ok_err(ERROR_INVALID_PARAMETER);
    ok(GetColorSpace((HDC)GetStockObject(BLACK_PEN)) == NULL, "GetColorSpace(pen)\n");
    ok(GetCurrentObject(NULL, OBJ_COLORSPACE) == NULL, "GetCurrentObject(NULL)\n");

    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdcScr);
}

static
void
Test_SetAndSelect(void)
{
    HGDIOBJ hStock = GetStockObject(20);
    HDC hdcScr = GetDC(NULL);
    HDC hdc = CreateCompatibleDC(hdcScr);
    LOGCOLORSPACEW lcs, lcsRead;
    LOGCOLORSPACEA lcsa;
    HCOLORSPACE hcs, hcs2;
    HPEN hpen = CreatePen(PS_SOLID, 1, 0);

    hcs = CreateCalibrated(&lcs);
    ok(hcs != NULL, "CreateColorSpaceW\n");
    ok(GetObjectType(hcs) == OBJ_COLORSPACE, "type\n");
    ok(hcs != (HCOLORSPACE)hStock, "created is the stock one\n");

    /* What was created is what is read back */
    FillMemory(&lcsRead, sizeof(lcsRead), 0xcc);
    ok(GetLogColorSpaceW(hcs, &lcsRead, sizeof(lcsRead)) == TRUE, "read back\n");
    ok(lcsRead.lcsSignature == LCS_SIGNATURE, "signature\n");
    ok(lcsRead.lcsVersion == 0x400, "version\n");
    ok(lcsRead.lcsSize == sizeof(lcsRead), "size\n");
    ok(lcsRead.lcsCSType == LCS_CALIBRATED_RGB, "type\n");
    ok(lcsRead.lcsIntent == LCS_GM_BUSINESS, "intent\n");
    ok(lcsRead.lcsGammaRed == 0x10000, "gamma red\n");
    ok(lcsRead.lcsGammaGreen == 0x20000, "gamma green\n");
    ok(lcsRead.lcsGammaBlue == 0x30000, "gamma blue\n");
    ok(lcsRead.lcsEndpoints.ciexyzRed.ciexyzX == 7, "red X\n");
    ok(lcsRead.lcsFilename[0] == 0, "file name\n");
    ok(GetObjectW(hcs, sizeof(lcsRead), &lcsRead) == (int)sizeof(lcsRead), "GetObject\n");
    ok(GetObjectW(hcs, sizeof(lcsRead) - 1, &lcsRead) == 0, "GetObject, short buffer\n");

    ZeroMemory(&lcsa, sizeof(lcsa));
    lcsa.lcsSignature = LCS_SIGNATURE;
    lcsa.lcsVersion = 0x400;
    lcsa.lcsSize = sizeof(lcsa);
    lcsa.lcsCSType = LCS_sRGB;
    lcsa.lcsIntent = LCS_GM_IMAGES;
    hcs2 = CreateColorSpaceA(&lcsa);
    ok(hcs2 != NULL, "CreateColorSpaceA\n");

    /* SetColorSpace returns the colour space that was selected before */
    ok(SetColorSpace(hdc, hcs) == (HCOLORSPACE)hStock, "first\n");
    ok(GetColorSpace(hdc) == hcs, "selected\n");
    ok(GetCurrentObject(hdc, OBJ_COLORSPACE) == (HGDIOBJ)hcs, "GetCurrentObject\n");
    ok(SetColorSpace(hdc, hcs) == hcs, "again\n");
    ok(SetColorSpace(hdc, hcs2) == hcs, "other\n");
    ok(GetColorSpace(hdc) == hcs2, "other selected\n");
    ok(SetColorSpace(hdc, (HCOLORSPACE)hStock) == hcs2, "stock\n");
    ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "stock selected\n");

    /* Not a colour space: nothing changes */
    SetLastError(0xdeadbeef);
    ok(SetColorSpace(hdc, NULL) == NULL, "NULL\n");
    ok_err(ERROR_INVALID_COLORSPACE);
    SetLastError(0xdeadbeef);
    ok(SetColorSpace(hdc, (HCOLORSPACE)hpen) == NULL, "pen\n");
    ok_err(ERROR_INVALID_COLORSPACE);
    SetLastError(0xdeadbeef);
    ok(SetColorSpace(hdc, (HCOLORSPACE)(ULONG_PTR)0x12345) == NULL, "garbage\n");
    ok_err(ERROR_INVALID_COLORSPACE);
    ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "still stock\n");
    SetLastError(0xdeadbeef);
    ok(SetColorSpace(NULL, hcs) == NULL, "NULL DC\n");
    ok_err(ERROR_INVALID_HANDLE);
    SetLastError(0xdeadbeef);
    ok(SetColorSpace((HDC)hpen, hcs) == NULL, "pen as DC\n");
    ok_err(ERROR_INVALID_HANDLE);

    /* SelectObject does the same and returns the colour space selected before */
    ok(SelectObject(hdc, hcs2) == (HGDIOBJ)hStock, "SelectObject\n");
    ok(GetColorSpace(hdc) == hcs2, "SelectObject, selected\n");
    ok(SelectObject(hdc, hStock) == (HGDIOBJ)hcs2, "SelectObject, stock\n");
    ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "SelectObject, stock selected\n");

    /* A colour space that is selected is not deleted; the stock one always "is" */
    SetColorSpace(hdc, hcs);
    ok(DeleteObject(hcs) == FALSE, "DeleteObject, selected\n");
    ok(GetObjectType(hcs) == OBJ_COLORSPACE, "still there\n");
    ok(DeleteColorSpace(hcs) == FALSE, "DeleteColorSpace, selected\n");
    ok(GetColorSpace(hdc) == hcs, "still selected\n");
    SetColorSpace(hdc, (HCOLORSPACE)hStock);
    ok(DeleteColorSpace(hcs) == TRUE, "deselected\n");
    ok(DeleteColorSpace(hcs) == FALSE, "twice\n");
    ok(DeleteObject(hcs2) == TRUE, "never selected, DeleteObject\n");

    /* A saved state holds it */
    hcs = CreateCalibrated(&lcs);
    {
        int saved;
        SetColorSpace(hdc, hcs);
        saved = SaveDC(hdc);
        SetColorSpace(hdc, (HCOLORSPACE)hStock);
        ok(DeleteColorSpace(hcs) == FALSE, "held by a saved state\n");
        ok(GetObjectType(hcs) == OBJ_COLORSPACE, "held, still there\n");
        RestoreDC(hdc, saved);
        ok(GetColorSpace(hdc) == hcs, "restored\n");
        ok(DeleteColorSpace(hcs) == FALSE, "selected again by the restore\n");
        SetColorSpace(hdc, (HCOLORSPACE)hStock);
        ok(DeleteColorSpace(hcs) == TRUE, "deselected after the restore\n");
    }

    /* The restore takes back what was selected at the save */
    hcs = CreateCalibrated(&lcs);
    {
        int saved = SaveDC(hdc);
        SetColorSpace(hdc, hcs);
        RestoreDC(hdc, saved);
        ok(GetColorSpace(hdc) == (HCOLORSPACE)hStock, "restore deselects\n");
        ok(DeleteColorSpace(hcs) == TRUE, "restore deselects, delete\n");
    }

    /* DeleteDC lets go of it */
    {
        HDC hdc2 = CreateCompatibleDC(hdcScr);
        hcs = CreateCalibrated(&lcs);
        SetColorSpace(hdc2, hcs);
        DeleteDC(hdc2);
        ok(DeleteColorSpace(hcs) == TRUE, "DeleteDC first\n");
    }

    DeleteObject(hpen);
    DeleteDC(hdc);
    ReleaseDC(NULL, hdcScr);
}

START_TEST(ColorSpace)
{
    Test_StockObject();
    Test_DefaultOfDCs();
    Test_SetAndSelect();
}
