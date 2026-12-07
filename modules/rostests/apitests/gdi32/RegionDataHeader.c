/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the header GetRegionData returns for regions made in many ways
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static
void
CheckHeader(HRGN hrgn, const char *pszName)
{
    DWORD cjData, cjRet;
    RGNDATA *pData;

    ok(hrgn != NULL, "%s: no region\n", pszName);
    if (hrgn == NULL)
        return;

    cjData = GetRegionData(hrgn, 0, NULL);
    ok(cjData >= sizeof(RGNDATAHEADER), "%s: GetRegionData returned %lu\n", pszName, cjData);
    if (cjData < sizeof(RGNDATAHEADER))
        return;

    pData = HeapAlloc(GetProcessHeap(), 0, cjData);
    memset(pData, 0xA5, cjData);
    cjRet = GetRegionData(hrgn, cjData, pData);
    ok(cjRet == cjData, "%s: GetRegionData returned %lu, expected %lu\n", pszName, cjRet, cjData);
    ok(pData->rdh.dwSize == sizeof(RGNDATAHEADER), "%s: dwSize %lu\n", pszName, pData->rdh.dwSize);
    ok(pData->rdh.iType == RDH_RECTANGLES, "%s: iType %lu\n", pszName, pData->rdh.iType);
    ok(pData->rdh.nRgnSize == pData->rdh.nCount * sizeof(RECT), "%s: nRgnSize %lu for %lu rectangles\n",
       pszName, pData->rdh.nRgnSize, pData->rdh.nCount);
    ok(cjData == sizeof(RGNDATAHEADER) + pData->rdh.nCount * sizeof(RECT), "%s: %lu bytes for %lu rectangles\n",
       pszName, cjData, pData->rdh.nCount);
    HeapFree(GetProcessHeap(), 0, pData);
}

static
HRGN
FromList(const RECT *prc, DWORD cRects)
{
    BYTE ajData[sizeof(RGNDATAHEADER) + 8 * sizeof(RECT)];
    RGNDATA *pData = (RGNDATA *)ajData;

    pData->rdh.dwSize = sizeof(RGNDATAHEADER);
    pData->rdh.iType = RDH_RECTANGLES;
    pData->rdh.nCount = cRects;
    pData->rdh.nRgnSize = cRects * sizeof(RECT);
    SetRectEmpty(&pData->rdh.rcBound);
    memcpy(pData->Buffer, prc, cRects * sizeof(RECT));
    return ExtCreateRegion(NULL, sizeof(RGNDATAHEADER) + cRects * sizeof(RECT), pData);
}

static
void
Test_Makers(void)
{
    static const RECT arcOne[] = { { 0, 0, 10, 10 } };
    static const RECT arcContained[] = { { 2, 2, 4, 4 }, { 0, 0, 10, 10 }, { 3, 1, 5, 9 } };
    static const RECT arcContaining[] = { { 0, 0, 10, 10 }, { 2, 2, 4, 4 } };
    static const RECT arcTwo[] = { { 0, 0, 10, 10 }, { 20, 0, 30, 10 } };
    static const RECT arcNone[] = { { 5, 5, 5, 9 }, { 9, 5, 3, 9 } };
    static const POINT aptTriangle[] = { { 0, 0 }, { 40, 0 }, { 0, 30 } };
    static const POINT aptLine[] = { { 0, 0 }, { 10, 10 }, { 20, 20 } };
    HRGN hrgn, hrgn2, hrgnDst;
    HDC hdc;
    INT iMode;

    hrgn = CreateRectRgn(0, 0, 0, 0); CheckHeader(hrgn, "empty rectangle"); DeleteObject(hrgn);
    hrgn = CreateRectRgn(1, 2, 30, 40); CheckHeader(hrgn, "rectangle"); DeleteObject(hrgn);
    hrgn = FromList(arcOne, 1); CheckHeader(hrgn, "list of one"); DeleteObject(hrgn);
    hrgn = FromList(arcContained, 3); CheckHeader(hrgn, "list with contained rectangles"); DeleteObject(hrgn);
    hrgn = FromList(arcContaining, 2); CheckHeader(hrgn, "list with a containing rectangle first"); DeleteObject(hrgn);
    hrgn = FromList(arcTwo, 2); CheckHeader(hrgn, "list of two"); DeleteObject(hrgn);
    hrgn = FromList(arcNone, 2); CheckHeader(hrgn, "list without a valid rectangle"); DeleteObject(hrgn);
    hrgn = CreatePolygonRgn(aptTriangle, 3, WINDING); CheckHeader(hrgn, "polygon"); DeleteObject(hrgn);
    hrgn = CreatePolygonRgn(aptLine, 3, ALTERNATE); CheckHeader(hrgn, "polygon enclosing nothing"); DeleteObject(hrgn);
    hrgn = CreateEllipticRgn(3, 4, 60, 41); CheckHeader(hrgn, "ellipse"); DeleteObject(hrgn);
    hrgn = CreateRoundRectRgn(0, 0, 100, 100, 2, 13); CheckHeader(hrgn, "round rectangle"); DeleteObject(hrgn);

    hrgn = CreateRectRgn(0, 0, 30, 30);
    hrgn2 = CreateRectRgn(10, 10, 50, 40);
    for (iMode = RGN_AND; iMode <= RGN_COPY; iMode++)
    {
        char szName[32];

        hrgnDst = CreateRectRgn(0, 0, 0, 0);
        CombineRgn(hrgnDst, hrgn, hrgn2, iMode);
        sprintf(szName, "CombineRgn mode %d", iMode);
        CheckHeader(hrgnDst, szName);
        DeleteObject(hrgnDst);
    }
    OffsetRgn(hrgn, 5, 7); CheckHeader(hrgn, "OffsetRgn");
    SetRectRgn(hrgn, 4, 4, 8, 8); CheckHeader(hrgn, "SetRectRgn");
    DeleteObject(hrgn2);
    DeleteObject(hrgn);

    hdc = CreateCompatibleDC(NULL);
    BeginPath(hdc);
    Ellipse(hdc, 0, 0, 37, 23);
    EndPath(hdc);
    hrgn = PathToRegion(hdc); CheckHeader(hrgn, "path"); DeleteObject(hrgn);

    hrgn = CreateRectRgn(2, 3, 20, 30);
    SelectClipRgn(hdc, hrgn);
    hrgn2 = CreateRectRgn(0, 0, 0, 0);
    ok(GetClipRgn(hdc, hrgn2) == 1, "GetClipRgn failed\n");
    CheckHeader(hrgn2, "clip region");
    DeleteObject(hrgn2);
    DeleteObject(hrgn);
    DeleteDC(hdc);
}

START_TEST(RegionDataHeader)
{
    Test_Makers();
}
