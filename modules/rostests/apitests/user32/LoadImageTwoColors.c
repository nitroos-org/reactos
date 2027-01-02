/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the bits per pixel LoadImage gives a bitmap with a small color table
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 8
#define CY 2

typedef struct
{
    WORD wId;
    WORD cBits;             /* of the source */
    BOOL bOneBit;           /* of the result */
    COLORREF clrFirst;      /* the pixel at the left of the last row, and the one right of it */
    COLORREF clrSecond;
    BOOL bTopDown;          /* the first row of the source is the top one */
} TEST;

static const TEST s_aTests[] =
{
    { 210, 1, TRUE,  RGB(0, 0, 0),       RGB(255, 255, 255) },
    { 211, 4, TRUE,  RGB(255, 255, 255), RGB(0, 0, 0) },
    { 212, 4, TRUE,  RGB(0, 0, 0),       RGB(255, 255, 255) },
    { 213, 8, TRUE,  RGB(255, 255, 255), RGB(0, 0, 0) },
    { 214, 8, TRUE,  RGB(0, 0, 0),       RGB(255, 255, 255) },
    { 215, 8, FALSE, RGB(255, 255, 255), RGB(0, 0, 0) },
    { 216, 8, FALSE, RGB(255, 255, 255), RGB(0, 0, 0) },
    { 217, 8, FALSE, RGB(0, 0, 255),     RGB(255, 0, 0) },
    { 218, 8, TRUE,  RGB(255, 255, 255), RGB(0, 0, 0), TRUE },
    { 219, 24, FALSE, RGB(255, 255, 255), RGB(0, 0, 0), TRUE },
    { 220, 1, TRUE,  RGB(255, 255, 255), RGB(0, 0, 0), TRUE },
    { 221, 4, TRUE,  RGB(255, 255, 255), RGB(0, 0, 0), TRUE },
};

static VOID Check(const TEST *pTest, PCSTR pszHow, HBITMAP hbm, WORD cBits, BOOL bSection, INT nScale)
{
    DIBSECTION ds;
    HGDIOBJ hbmOld;
    HDC hdc;
    INT cb;

    ok(hbm != NULL, "%u, %s: no bitmap\n", pTest->wId, pszHow);
    if (!hbm)
        return;

    ZeroMemory(&ds, sizeof(ds));
    cb = GetObjectW(hbm, sizeof(ds), &ds);
    ok(cb == (bSection ? sizeof(DIBSECTION) : sizeof(BITMAP)), "%u, %s: size %d\n", pTest->wId, pszHow, cb);
    ok(ds.dsBm.bmBitsPixel == cBits, "%u, %s: %u bits, expected %u\n", pTest->wId, pszHow, ds.dsBm.bmBitsPixel, cBits);
    ok(ds.dsBm.bmPlanes == 1, "%u, %s: %u planes\n", pTest->wId, pszHow, ds.dsBm.bmPlanes);
    ok(ds.dsBm.bmWidth == CX * nScale && ds.dsBm.bmHeight == CY * nScale, "%u, %s: %ldx%ld\n", pTest->wId, pszHow,
       ds.dsBm.bmWidth, ds.dsBm.bmHeight);

    hdc = CreateCompatibleDC(NULL);
    hbmOld = SelectObject(hdc, hbm);
    /* The pixel above the first one has the other color */
    ok(GetPixel(hdc, 0, 0) == pTest->clrSecond, "%u, %s: top pixel 0x%lx, expected 0x%lx\n", pTest->wId, pszHow,
       GetPixel(hdc, 0, 0), pTest->clrSecond);
    ok(GetPixel(hdc, 0, CY * nScale - 1) == pTest->clrFirst, "%u, %s: first pixel 0x%lx, expected 0x%lx\n", pTest->wId, pszHow,
       GetPixel(hdc, 0, CY * nScale - 1), pTest->clrFirst);
    ok(GetPixel(hdc, nScale, CY * nScale - 1) == pTest->clrSecond, "%u, %s: second pixel 0x%lx, expected 0x%lx\n", pTest->wId,
       pszHow, GetPixel(hdc, nScale, CY * nScale - 1), pTest->clrSecond);
    SelectObject(hdc, hbmOld);
    DeleteDC(hdc);
    DeleteObject(hbm);
}

/* LoadImage gives no bitmap. The last error is not the same in 32 and 64 bits. */
static VOID CheckNone(const TEST *pTest, PCSTR pszHow, HBITMAP hbm)
{
    ok(hbm == NULL, "%u, %s: a bitmap\n", pTest->wId, pszHow);
    if (hbm)
        DeleteObject(hbm);
}

static VOID TestFile(const TEST *pTest, PCWSTR pszFile, WORD cBits)
{
    HRSRC hRes = FindResourceW(NULL, MAKEINTRESOURCEW(pTest->wId), (LPCWSTR)RT_BITMAP);
    const BITMAPINFOHEADER *pHeader = (const BITMAPINFOHEADER *)LockResource(LoadResource(NULL, hRes));
    DWORD cb = SizeofResource(NULL, hRes), cbWritten;
    BITMAPFILEHEADER bfh;
    HBITMAP hbm;
    HANDLE hFile;

    ok(pHeader != NULL, "%u: no resource\n", pTest->wId);
    if (!pHeader)
        return;
    bfh.bfType = 0x4D42;
    bfh.bfSize = sizeof(bfh) + cb;
    bfh.bfReserved1 = bfh.bfReserved2 = 0;
    bfh.bfOffBits = sizeof(bfh) + sizeof(BITMAPINFOHEADER) + pHeader->biClrUsed * sizeof(RGBQUAD);

    hFile = CreateFileW(pszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "No file\n");
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    WriteFile(hFile, &bfh, sizeof(bfh), &cbWritten, NULL);
    WriteFile(hFile, pHeader, cb, &cbWritten, NULL);
    CloseHandle(hFile);

    SetLastError(0xDEADBEEF);
    hbm = (HBITMAP)LoadImageW(NULL, pszFile, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE);
    if (pTest->bTopDown)
    {
        ok(GetLastError() == ERROR_SUCCESS, "%u, file: error %lu\n", pTest->wId, GetLastError());
        CheckNone(pTest, "file", hbm);
    }
    else
        Check(pTest, "file", hbm, cBits, FALSE, 1);
}

START_TEST(LoadImageTwoColors)
{
    HINSTANCE hInst = GetModuleHandleW(NULL);
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    HDC hdc = GetDC(NULL);
    WORD cScreen = (WORD)(GetDeviceCaps(hdc, BITSPIXEL) * GetDeviceCaps(hdc, PLANES));
    HBITMAP hbm;
    UINT i;

    ReleaseDC(NULL, hdc);
    if (cScreen < 16)
    {
        skip("The screen has %u bits per pixel\n", cScreen);
        return;
    }
    if (!GetTempPathW(_countof(szDir), szDir) || !GetTempFileNameW(szDir, L"two", 0, szFile))
    {
        skip("No temporary file\n");
        return;
    }

    for (i = 0; i < _countof(s_aTests); i++)
    {
        const TEST *pTest = &s_aTests[i];
        PCWSTR pszName = MAKEINTRESOURCEW(pTest->wId);
        WORD cBits = pTest->bOneBit ? 1 : cScreen;

        if (pTest->bTopDown && !pTest->bOneBit)
        {
            CheckNone(pTest, "LoadBitmap", LoadBitmapW(hInst, pszName));
            CheckNone(pTest, "no flag", (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 0, 0, 0));
        }
        else
        {
            Check(pTest, "LoadBitmap", LoadBitmapW(hInst, pszName), cBits, FALSE, 1);
            Check(pTest, "no flag", (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 0, 0, 0), cBits, FALSE, 1);
            Check(pTest, "LR_LOADMAP3DCOLORS", (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 0, 0, LR_LOADMAP3DCOLORS),
                  cBits, FALSE, 1);
        }
        hbm = (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 2 * CX, 2 * CY, 0);
        if (pTest->bTopDown)
            CheckNone(pTest, "twice the size", hbm);
        else
            Check(pTest, "twice the size", hbm, cBits, FALSE, 2);
        Check(pTest, "LR_CREATEDIBSECTION", (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION),
              pTest->cBits, TRUE, 1);

        /* The color of the first pixel is not changed in a bitmap of 1 bit per pixel */
        if (pTest->bOneBit)
        {
            Check(pTest, "LR_LOADTRANSPARENT", (HBITMAP)LoadImageW(hInst, pszName, IMAGE_BITMAP, 0, 0, LR_LOADTRANSPARENT),
                  1, FALSE, 1);
        }
        TestFile(pTest, szFile, cBits);
    }
    DeleteFileW(szFile);
}
