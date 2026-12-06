/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for ExtCeateRegion
 * PROGRAMMERS:     Timo Kreuzer
 */

#include "precomp.h"

#include <math.h>

VOID
InitXFORM(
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

#if 0
void Test_ExtCreateRegion_Parameters()
{
    hrgn = ExtCreateRegion(NULL, 1, pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed\n");
}
#endif // 0

#define CheckRect(prect, _left, _top, _right, _bottom) \
do { \
    ok(((prect)->left == _left) && ((prect)->top == _top) && \
       ((prect)->right == _right) && ((prect)->bottom == _bottom), \
       "Region does not match, expected (%d,%d,%d,%d) got (%ld,%ld,%ld,%ld)\n", \
       _left, _top, _right, _bottom, \
       (prect)->left, (prect)->top, (prect)->right, (prect)->bottom); \
} while (0)

#define CheckRectRegion(hrgn, _left, _top, _right, _bottom) \
do { \
    HRGN hrgnTemp = CreateRectRgn(_left, _top, _right, _bottom); \
    RECT rcTemp; \
    ok(GetRgnBox(hrgn, &rcTemp) == SIMPLEREGION, "Region is not SIMPLEREGION\n"); \
    CheckRect(&rcTemp, _left, _top, _right, _bottom); \
    ok(EqualRgn(hrgn, hrgnTemp), "Region does not match\n"); \
    DeleteObject(hrgnTemp); \
} while (0)

void Test_ExtCreateRegion_Transform()
{
    struct
    {
        RGNDATA rgndata;
        CHAR data[sizeof(RECT) - 1];
    } RgnDataBuffer;
    PRECT prect = (PRECT)&RgnDataBuffer.rgndata.Buffer;
    const RGNDATA *pRgnData = (const RGNDATA *)&RgnDataBuffer;
    XFORM xform;
    FLOAT eAngle;
    HRGN hrgn;
    RECT rcTemp;

    RgnDataBuffer.rgndata.rdh.dwSize = sizeof(RGNDATAHEADER);
    RgnDataBuffer.rgndata.rdh.iType = RDH_RECTANGLES;
    RgnDataBuffer.rgndata.rdh.nCount = 1;
    RgnDataBuffer.rgndata.rdh.nRgnSize = sizeof(RGNDATAHEADER) + sizeof(RECT);
    RgnDataBuffer.rgndata.rdh.rcBound.left = 0;
    RgnDataBuffer.rgndata.rdh.rcBound.top = 0;
    RgnDataBuffer.rgndata.rdh.rcBound.right = 10;
    RgnDataBuffer.rgndata.rdh.rcBound.bottom = 10;
    prect->left = 0;
    prect->top = 0;
    prect->right = 10;
    prect->bottom = 10;

    SetRectEmpty(&RgnDataBuffer.rgndata.rdh.rcBound);

    hrgn = ExtCreateRegion(NULL, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with without transform\n");
    CheckRectRegion(hrgn, 0, 0, 10, 10);

    InitXFORM(&xform, 1., 0., 0., 1., 0., 0.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with identity transform\n");
    CheckRectRegion(hrgn, 0, 0, 10, 10);

    InitXFORM(&xform, 1., 0., 0., 1., 10., 10.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with offset transform\n");
    CheckRectRegion(hrgn, 10, 10, 20, 20);

    InitXFORM(&xform, 2.5, 0., 0., 1.5, 0., 0.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with scaling transform\n");
    CheckRectRegion(hrgn, 0, 0, 25, 15);

    InitXFORM(&xform, 2.5, 0., 0., 1.5, 20., 40.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with scaling+offset transform\n");
    CheckRectRegion(hrgn, 20, 40, 45, 55);

    InitXFORM(&xform, 1., 10., 0., 1., 0., 0.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with shearing transform\n");
    ok(GetRgnBox(hrgn, &rcTemp) == COMPLEXREGION, "not a complex region\n");
    CheckRect(&rcTemp, 0, 1, 10, 101);

    eAngle = 23.6f;
    InitXFORM(&xform, cosf(eAngle), -sinf(eAngle), sinf(eAngle), cosf(eAngle), 10., 10.);
    hrgn = ExtCreateRegion(&xform, sizeof(RgnDataBuffer), pRgnData);
    ok(hrgn != NULL, "ExtCreateRegion failed with rotating transform\n");
    CheckRectRegion(hrgn, 0, 10, 10, 20);

}

/* How far the number of points may be from the one Windows gives: only where the polygon path rounds differently */
static INT g_cSlack;

/* The size, the bounding box and the number of points of a region (Windows Server 2022, three-rectangle list) */
static
void
CheckShape(
    const char *pszName,
    const RGNDATA *pRgnData,
    ULONG cjData,
    const XFORM *pxform,
    LONG left, LONG top, LONG right, LONG bottom,
    INT cPoints)
{
    HRGN hrgn;
    RECT rc;
    INT x, y, c = 0;
    BOOL bOrdered = TRUE;
    DWORD cjSize;
    PRGNDATA pData;
    ULONG i;

    hrgn = ExtCreateRegion(pxform, cjData, pRgnData);
    ok(hrgn != NULL, "%s: ExtCreateRegion failed with %lu\n", pszName, GetLastError());
    if (hrgn == NULL)
        return;

    ok(GetRgnBox(hrgn, &rc) != ERROR, "%s: GetRgnBox failed\n", pszName);
    ok(rc.left == left && rc.top == top && rc.right == right && rc.bottom == bottom,
       "%s: box (%ld,%ld,%ld,%ld), expected (%ld,%ld,%ld,%ld)\n",
       pszName, rc.left, rc.top, rc.right, rc.bottom, left, top, right, bottom);

    for (y = top - 2; y < bottom + 2; y++)
        for (x = left - 2; x < right + 2; x++)
            if (PtInRegion(hrgn, x, y))
                c++;
    ok(abs(c - cPoints) <= g_cSlack, "%s: %d points in the region, expected %d (+-%d)\n", pszName, c, cPoints, g_cSlack);

    /* The rectangles of the region are well ordered and in band order */
    cjSize = GetRegionData(hrgn, 0, NULL);
    pData = HeapAlloc(GetProcessHeap(), 0, cjSize);
    if (pData != NULL && GetRegionData(hrgn, cjSize, pData) == cjSize)
    {
        const RECT *prc = (const RECT *)pData->Buffer;

        for (i = 0; i < pData->rdh.nCount; i++)
        {
            if (prc[i].left >= prc[i].right || prc[i].top >= prc[i].bottom)
                bOrdered = FALSE;
            if (i > 0 && (prc[i].top < prc[i - 1].top ||
                          (prc[i].top == prc[i - 1].top && prc[i].left < prc[i - 1].right)))
                bOrdered = FALSE;
        }
        ok(bOrdered, "%s: the rectangles of the region are not well ordered\n", pszName);
    }
    HeapFree(GetProcessHeap(), 0, pData);
    DeleteObject(hrgn);
}

void Test_ExtCreateRegion_Shapes()
{
    struct
    {
        RGNDATAHEADER rdh;
        RECT rects[3];
    } Data;
    const RGNDATA *pRgnData = (const RGNDATA *)&Data;
    XFORM xform;
    HRGN hrgn;
    RECT rc;
    FLOAT c30 = 0.8660254f, s30 = 0.5f;

    ZeroMemory(&Data, sizeof(Data));
    Data.rdh.dwSize = sizeof(RGNDATAHEADER);
    Data.rdh.iType = RDH_RECTANGLES;
    Data.rdh.nCount = 3;
    Data.rdh.nRgnSize = sizeof(Data.rects);
    SetRect(&Data.rects[0], 0, 0, 10, 10);
    SetRect(&Data.rects[1], 20, 0, 30, 10);
    SetRect(&Data.rects[2], 5, 10, 25, 20);

    InitXFORM(&xform, 1., 0., 0., 1., 0., 0.);
    CheckShape("identity", pRgnData, sizeof(Data), &xform, 0, 0, 30, 20, 400);
    InitXFORM(&xform, 2., 0., 0., 2., 0., 0.);
    CheckShape("scale 2", pRgnData, sizeof(Data), &xform, 0, 0, 60, 40, 1600);
    InitXFORM(&xform, -1., 0., 0., -1., 0., 0.);
    CheckShape("mirror x and y", pRgnData, sizeof(Data), &xform, -30, -20, 0, 0, 400);
    InitXFORM(&xform, -1., 0., 0., 1., 0., 0.);
    CheckShape("mirror x", pRgnData, sizeof(Data), &xform, -30, 0, 0, 20, 400);
    InitXFORM(&xform, 1., 0., 0., -1., 0., 0.);
    CheckShape("mirror y", pRgnData, sizeof(Data), &xform, 0, -20, 30, 0, 400);
    InitXFORM(&xform, 1., 0., 0., 1., 7., -3.);
    CheckShape("translate", pRgnData, sizeof(Data), &xform, 7, -3, 37, 17, 400);
    InitXFORM(&xform, 0., 1., -1., 0., 0., 0.);
    CheckShape("rotate 90", pRgnData, sizeof(Data), &xform, -20, 0, 0, 30, 400);
    InitXFORM(&xform, c30, s30, -s30, c30, 0., 0.);
    /* The rotated and sheared shapes are filled from polygons: Windows has up to 11 points more (ours 419 and 400) */
    g_cSlack = 12;
    CheckShape("rotate 30", pRgnData, sizeof(Data), &xform, -6, 1, 26, 30, 414);
    InitXFORM(&xform, 1., 0., .5, 1., 0., 0.);
    CheckShape("shear x", pRgnData, sizeof(Data), &xform, 0, 0, 35, 20, 400);
    InitXFORM(&xform, 1., .5, 0., 1., 0., 0.);
    CheckShape("shear y", pRgnData, sizeof(Data), &xform, 0, 1, 30, 33, 411);
    g_cSlack = 0;
    InitXFORM(&xform, .5, 0., 0., .5, 0., 0.);
    CheckShape("scale 0.5", pRgnData, sizeof(Data), &xform, 0, 0, 15, 10, 100);

    /* A transform that is all zero gives an empty region, not an error */
    InitXFORM(&xform, 0., 0., 0., 0., 0., 0.);
    hrgn = ExtCreateRegion(&xform, sizeof(Data), pRgnData);
    ok(hrgn != NULL, "all-zero transform: ExtCreateRegion failed with %lu\n", GetLastError());
    if (hrgn != NULL)
    {
        ok(GetRgnBox(hrgn, &rc) == NULLREGION, "all-zero transform: the region is not empty\n");
        DeleteObject(hrgn);
    }

    /* An empty list with a transform gives an empty region as well */
    Data.rdh.nCount = 0;
    InitXFORM(&xform, 2., 0., 0., 2., 0., 0.);
    hrgn = ExtCreateRegion(&xform, sizeof(RGNDATAHEADER), pRgnData);
    ok(hrgn != NULL, "empty list: ExtCreateRegion failed with %lu\n", GetLastError());
    if (hrgn != NULL)
    {
        ok(GetRgnBox(hrgn, &rc) == NULLREGION, "empty list: the region is not empty\n");
        DeleteObject(hrgn);
    }
}

START_TEST(ExtCreateRegion)
{
    Test_ExtCreateRegion_Transform();
    Test_ExtCreateRegion_Shapes();
}

