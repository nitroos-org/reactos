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

START_TEST(ExtCreateRegionList)
{
    Test_NoValidRect();
}
