/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for regions made by ExtCreateRegion from a list of rectangles
 */

#include "precomp.h"

static
void
InitXform(
    PXFORM pxform,
    FLOAT eM11,
    FLOAT eM12,
    FLOAT eM21,
    FLOAT eM22,
    FLOAT eDx,
    FLOAT eDy)
{
    pxform->eM11 = eM11;
    pxform->eM12 = eM12;
    pxform->eM21 = eM21;
    pxform->eM22 = eM22;
    pxform->eDx = eDx;
    pxform->eDy = eDy;
}

/* A region must report the rectangles it holds: a list without a valid rectangle gives an empty region */
static
void
CheckEmptyRegion(
    const char *pszName,
    HRGN hrgn)
{
    RGNDATA data;
    RECT rcBox;
    DWORD cb;

    ok(hrgn != NULL, "%s: no region\n", pszName);
    if (hrgn == NULL)
        return;

    ok(GetRgnBox(hrgn, &rcBox) == NULLREGION, "%s: not a NULLREGION\n", pszName);
    cb = GetRegionData(hrgn, 0, NULL);
    ok(cb == sizeof(RGNDATAHEADER), "%s: region data is %lu bytes, expected %lu\n", pszName, cb, (DWORD)sizeof(RGNDATAHEADER));
    if (cb == sizeof(RGNDATAHEADER))
    {
        ok(GetRegionData(hrgn, cb, &data) == cb, "%s: GetRegionData failed\n", pszName);
        ok(data.rdh.nCount == 0, "%s: nCount is %lu\n", pszName, data.rdh.nCount);
    }
    DeleteObject(hrgn);
}

static
void
Test_NoValidRect(void)
{
    static const RECT arcJunk[3] = { {5, 5, 5, 9}, {7, 7, 3, 9}, {2, 8, 6, 8} };
    struct
    {
        RGNDATAHEADER rdh;
        RECT arc[3];
    } buf;
    XFORM xform;
    POINT apt[3] = { {0, 0}, {10, 10}, {20, 20} };
    DWORD i;

    for (i = 0; i <= 3; i++)
    {
        memset(&buf, 0, sizeof(buf));
        buf.rdh.dwSize = sizeof(RGNDATAHEADER);
        buf.rdh.iType = RDH_RECTANGLES;
        buf.rdh.nCount = i;
        buf.rdh.nRgnSize = i * sizeof(RECT);
        memcpy(buf.arc, arcJunk, sizeof(arcJunk));
        InitXform(&xform, 1., 0., 0., 1., 0., 0.);

        /* One rectangle without a transform is made by gdi32 */
        if (i != 1)
            CheckEmptyRegion("list without a valid rectangle", ExtCreateRegion(NULL, sizeof(RGNDATAHEADER) + i * sizeof(RECT), (RGNDATA *)&buf));
        if (i != 0)
            CheckEmptyRegion("list without a valid rectangle, transform", ExtCreateRegion(&xform, sizeof(RGNDATAHEADER) + i * sizeof(RECT), (RGNDATA *)&buf));
    }

    /* Regions made by other calls that may find nothing to put in */
    CheckEmptyRegion("collinear polygon", CreatePolygonRgn(apt, 3, WINDING));
    CheckEmptyRegion("collinear polygon, alternate", CreatePolygonRgn(apt, 3, ALTERNATE));
}

/* Builds a region from a list of rectangles, returns the rectangles of the result.
   Returns -1 if the region could not be created. */
static
INT
RegionRects(
    const RECT *prcIn,
    DWORD cIn,
    const XFORM *pxform,
    RECT *prcOut,
    DWORD cOutMax,
    RECT *prcBox)
{
    SIZE_T cbData = sizeof(RGNDATAHEADER) + cIn * sizeof(RECT);
    RGNDATA *pData = calloc(1, cbData ? cbData : 1);
    HRGN hrgn;
    DWORD cbNeed, cOut;
    RGNDATA *pOut;

    pData->rdh.dwSize = sizeof(RGNDATAHEADER);
    pData->rdh.iType = RDH_RECTANGLES;
    pData->rdh.nCount = cIn;
    pData->rdh.nRgnSize = cIn * sizeof(RECT);
    /* The bounding box is not used: leave it wrong on purpose */
    SetRect(&pData->rdh.rcBound, 1000, 1000, -1000, -1000);
    if (cIn != 0)
        memcpy(pData->Buffer, prcIn, cIn * sizeof(RECT));

    hrgn = ExtCreateRegion(pxform, (DWORD)cbData, pData);
    free(pData);
    if (hrgn == NULL)
        return -1;

    cbNeed = GetRegionData(hrgn, 0, NULL);
    pOut = malloc(cbNeed);
    ok(GetRegionData(hrgn, cbNeed, pOut) == cbNeed, "GetRegionData failed\n");
    cOut = pOut->rdh.nCount;
    ok(cbNeed == sizeof(RGNDATAHEADER) + cOut * sizeof(RECT), "wrong size %lu for %lu rects\n", cbNeed, cOut);
    if (prcBox != NULL)
        *prcBox = pOut->rdh.rcBound;
    if (cOut <= cOutMax)
        memcpy(prcOut, pOut->Buffer, cOut * sizeof(RECT));
    free(pOut);
    DeleteObject(hrgn);
    return (INT)cOut;
}

static
void
CheckRects(
    const char *pszName,
    const RECT *prcIn,
    DWORD cIn,
    const RECT *prcExpected,
    INT cExpected,
    const RECT *prcBoxExpected)
{
    RECT arc[32], rcBox;
    INT cOut, i;

    cOut = RegionRects(prcIn, cIn, NULL, arc, 32, &rcBox);
    ok(cOut == cExpected, "%s: expected %d rects, got %d\n", pszName, cExpected, cOut);
    if (cOut != cExpected || cOut > 32)
        return;
    for (i = 0; i < cOut; i++)
    {
        ok(EqualRect(&arc[i], &prcExpected[i]),
           "%s: rect %d: expected (%ld,%ld,%ld,%ld) got (%ld,%ld,%ld,%ld)\n", pszName, i,
           prcExpected[i].left, prcExpected[i].top, prcExpected[i].right, prcExpected[i].bottom,
           arc[i].left, arc[i].top, arc[i].right, arc[i].bottom);
    }
    if (prcBoxExpected != NULL)
        ok(EqualRect(&rcBox, prcBoxExpected), "%s: wrong bounding box (%ld,%ld,%ld,%ld)\n", pszName,
           rcBox.left, rcBox.top, rcBox.right, rcBox.bottom);
}

/* Small fixed set: the rectangles of the result are the banded form, whatever the order of the input */
static
void
Test_Equality(void)
{
    /* Two bands of two rectangles each */
    static const RECT rcOrdered[] = { {0, 0, 10, 5}, {20, 0, 30, 5}, {5, 10, 15, 12}, {40, 10, 50, 12} };
    static const RECT rcOrderedBox = {0, 0, 50, 12};
    /* The same rectangles in another order */
    static const RECT rcShuffled[] = { {40, 10, 50, 12}, {20, 0, 30, 5}, {0, 0, 10, 5}, {5, 10, 15, 12} };
    /* Rectangles that touch in a band are joined, equal bands one above the other are joined */
    static const RECT rcTouch[] = { {0, 0, 10, 1}, {10, 0, 20, 1}, {25, 0, 30, 1}, {0, 1, 20, 2}, {25, 1, 30, 2} };
    static const RECT rcTouchOut[] = { {0, 0, 20, 2}, {25, 0, 30, 2} };
    static const RECT rcTouchBox = {0, 0, 30, 2};
    /* Overlapping rectangles */
    static const RECT rcOverlap[] = { {0, 0, 10, 10}, {5, 5, 15, 15} };
    static const RECT rcOverlapOut[] = { {0, 0, 10, 5}, {0, 5, 15, 10}, {5, 10, 15, 15} };
    static const RECT rcOverlapBox = {0, 0, 15, 15};
    /* Empty and inverted rectangles are ignored */
    static const RECT rcJunk[] = { {5, 5, 5, 9}, {7, 7, 3, 9}, {1, 1, 4, 3}, {9, 9, 2, 2}, {2, 8, 6, 8} };
    static const RECT rcJunkOut[] = { {1, 1, 4, 3} };
    static const RECT rcJunkBox = {1, 1, 4, 3};
    /* Bands that do not touch, rectangles with gaps */
    static const RECT rcGap[] = { {0, 0, 4, 2}, {6, 0, 9, 2}, {0, 5, 4, 7}, {0, 8, 4, 9} };
    static const RECT rcGapBox = {0, 0, 9, 9};
    /* One band split in the middle by a taller rectangle */
    static const RECT rcTall[] = { {0, 0, 5, 2}, {10, 0, 15, 4} };
    static const RECT rcTallOut[] = { {0, 0, 5, 2}, {10, 0, 15, 2}, {10, 2, 15, 4} };
    RECT arc[32], rcBox;
    XFORM xform;
    INT c;

    CheckRects("ordered", rcOrdered, 4, rcOrdered, 4, &rcOrderedBox);
    CheckRects("shuffled", rcShuffled, 4, rcOrdered, 4, &rcOrderedBox);
    CheckRects("touching", rcTouch, 5, rcTouchOut, 2, &rcTouchBox);
    CheckRects("overlapping", rcOverlap, 2, rcOverlapOut, 3, &rcOverlapBox);
    CheckRects("junk", rcJunk, 5, rcJunkOut, 1, &rcJunkBox);
    CheckRects("gaps", rcGap, 4, rcGap, 4, &rcGapBox);
    CheckRects("tall", rcTall, 2, rcTallOut, 3, NULL);

    /* Transforms: identity, translate, scale of an ordered list */
    InitXform(&xform, 1., 0., 0., 1., 0., 0.);
    c = RegionRects(rcOrdered, 4, &xform, arc, 32, &rcBox);
    ok(c == 4, "identity: %d rects\n", c);
    if (c == 4)
        ok(memcmp(arc, rcOrdered, sizeof(rcOrdered)) == 0, "identity: wrong rects\n");
    InitXform(&xform, 1., 0., 0., 1., 100., 200.);
    c = RegionRects(rcOrdered, 4, &xform, arc, 32, &rcBox);
    ok(c == 4, "translate: %d rects\n", c);
    if (c == 4)
    {
        ok(arc[0].left == 100 && arc[0].top == 200 && arc[0].right == 110 && arc[0].bottom == 205, "translate: wrong first rect\n");
        ok(arc[3].left == 140 && arc[3].top == 210 && arc[3].right == 150 && arc[3].bottom == 212, "translate: wrong last rect\n");
    }
    InitXform(&xform, 2., 0., 0., 3., 0., 0.);
    c = RegionRects(rcOrdered, 4, &xform, arc, 32, &rcBox);
    ok(c == 4, "scale: %d rects\n", c);
    if (c == 4)
    {
        ok(arc[0].left == 0 && arc[0].top == 0 && arc[0].right == 20 && arc[0].bottom == 15, "scale: wrong first rect\n");
        ok(arc[3].left == 80 && arc[3].top == 30 && arc[3].right == 100 && arc[3].bottom == 36, "scale: wrong last rect\n");
    }

    /* Refused input */
    {
        RECT rc = {0, 0, 4, 4};
        struct { RGNDATAHEADER h; RECT r; } buf;
        HRGN hrgn;

        memset(&buf, 0, sizeof(buf));
        buf.h.dwSize = sizeof(RGNDATAHEADER);
        buf.h.iType = RDH_RECTANGLES;
        buf.h.nCount = 1;
        buf.r = rc;

        buf.h.nCount = 0x10000001; /* count * sizeof(RECT) overflows 32 bits */
        hrgn = ExtCreateRegion(NULL, sizeof(buf), (RGNDATA *)&buf);
        ok(hrgn == NULL, "nCount 0x10000001 accepted\n");
        if (hrgn) DeleteObject(hrgn);
        buf.h.nCount = 2; /* more rectangles than the buffer holds */
        hrgn = ExtCreateRegion(NULL, sizeof(buf), (RGNDATA *)&buf);
        ok(hrgn == NULL, "nCount larger than the buffer accepted\n");
        if (hrgn) DeleteObject(hrgn);
        buf.h.nCount = 1;
        buf.h.dwSize = 28;
        hrgn = ExtCreateRegion(&xform, sizeof(buf), (RGNDATA *)&buf);
        ok(hrgn == NULL, "wrong header size accepted\n");
        if (hrgn) DeleteObject(hrgn);
        buf.h.dwSize = sizeof(RGNDATAHEADER);
        buf.h.iType = 2;
        hrgn = ExtCreateRegion(&xform, sizeof(buf), (RGNDATA *)&buf);
        ok(hrgn == NULL, "wrong type accepted\n");
        if (hrgn) DeleteObject(hrgn);
    }
}

/* Builds a region of cRects rectangles of the given kind: 0 one band, 1 one band in random order, 2 one line each */
static
BOOL
LargeRegion(
    INT iKind,
    DWORD cRects,
    DWORD *pdwMs,
    INT *pcOut,
    RECT *prcBox)
{
    SIZE_T cbData = sizeof(RGNDATAHEADER) + (SIZE_T)cRects * sizeof(RECT);
    RGNDATA *pData = calloc(1, cbData);
    RECT *prc;
    DWORD i, dwStart;
    HRGN hrgn;

    if (pData == NULL)
        return FALSE;
    prc = (RECT *)pData->Buffer;
    pData->rdh.dwSize = sizeof(RGNDATAHEADER);
    pData->rdh.iType = RDH_RECTANGLES;
    pData->rdh.nCount = cRects;
    pData->rdh.nRgnSize = cRects * sizeof(RECT);
    for (i = 0; i < cRects; i++)
    {
        if (iKind == 2)
            SetRect(&prc[i], (i * 7) % 61, i, (i * 7) % 61 + 20, i + 1);
        else
            SetRect(&prc[i], 2 * i, 0, 2 * i + 1, 1);
    }
    if (iKind == 1)
    {
        DWORD seed = 12345;
        for (i = cRects - 1; i > 0; i--)
        {
            DWORD j;
            RECT rcTmp;
            seed = seed * 1103515245 + 12345;
            j = (seed >> 8) % (i + 1);
            rcTmp = prc[i]; prc[i] = prc[j]; prc[j] = rcTmp;
        }
    }
    SetRect(&pData->rdh.rcBound, 0, 0, 1, 1);

    dwStart = GetTickCount();
    hrgn = ExtCreateRegion(NULL, (DWORD)cbData, pData);
    *pdwMs = GetTickCount() - dwStart;
    free(pData);
    if (hrgn == NULL)
        return FALSE;
    *pcOut = GetRegionData(hrgn, 0, NULL);
    *pcOut = (*pcOut - sizeof(RGNDATAHEADER)) / sizeof(RECT);
    GetRgnBox(hrgn, prcBox);
    DeleteObject(hrgn);
    return TRUE;
}

static
void
Test_Large(void)
{
    static const char *const apszKind[] = { "one band", "shuffled", "one line each" };
    INT iKind;

    for (iKind = 0; iKind < 3; iKind++)
    {
        DWORD dwMs = 0;
        INT cOut = 0;
        RECT rcBox = {0};
        BOOL bOk = LargeRegion(iKind, 100000, &dwMs, &cOut, &rcBox);

        ok(bOk, "%s: ExtCreateRegion of 100000 rectangles failed\n", apszKind[iKind]);
        if (!bOk)
            continue;
        ok(dwMs < 5000, "%s: ExtCreateRegion of 100000 rectangles took %lu ms\n", apszKind[iKind], dwMs);
        ok(cOut == 100000, "%s: expected 100000 rectangles, got %d\n", apszKind[iKind], cOut);
        if (iKind == 2)
            ok(rcBox.left == 0 && rcBox.top == 0 && rcBox.right == 80 && rcBox.bottom == 100000,
               "%s: wrong bounding box (%ld,%ld,%ld,%ld)\n", apszKind[iKind], rcBox.left, rcBox.top, rcBox.right, rcBox.bottom);
        else
            ok(rcBox.left == 0 && rcBox.top == 0 && rcBox.right == 199999 && rcBox.bottom == 1,
               "%s: wrong bounding box (%ld,%ld,%ld,%ld)\n", apszKind[iKind], rcBox.left, rcBox.top, rcBox.right, rcBox.bottom);
    }
}

START_TEST(ExtCreateRegionList)
{
    Test_NoValidRect();
    Test_Equality();
    Test_Large();
}
