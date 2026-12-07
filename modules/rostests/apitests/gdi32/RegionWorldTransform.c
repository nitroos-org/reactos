/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test FillRgn, PaintRgn, FrameRgn and InvertRgn of regions with many rectangles under a rotation or a shear
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 400
#define CY 400

static HDC hdcTest, hdcRef;
static PULONG pulTest, pulRef;

static
HDC
CreateDibDC(PULONG *ppulBits)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID*)ppulBits, NULL, 0);

    if (hdc == NULL || hbmp == NULL)
        return NULL;
    SelectObject(hdc, hbmp);
    return hdc;
}

static
void
Clear(HDC hdc)
{
    SetGraphicsMode(hdc, GM_ADVANCED);
    ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
    PatBlt(hdc, 0, 0, CX, CY, WHITENESS);
}

/* A grid of separate squares (even coordinates, so that the transforms below map them onto whole pixels) */
static
HRGN
MakeSquares(INT cSide, INT cxSquare, INT cxStep)
{
    HRGN hrgn = CreateRectRgn(0, 0, 0, 0), hrgnSquare;
    INT x, y;

    for (y = 0; y < cSide; y++)
    {
        for (x = 0; x < cSide; x++)
        {
            hrgnSquare = CreateRectRgn(x * cxStep, y * cxStep, x * cxStep + cxSquare, y * cxStep + cxSquare);
            CombineRgn(hrgn, hrgn, hrgnSquare, RGN_OR);
            DeleteObject(hrgnSquare);
        }
    }

    return hrgn;
}

/* The frame FrameRgn draws for one rectangle of a region of separate rectangles, as a region */
static
HRGN
MakeFrames(HRGN hrgn, INT cx, INT cy)
{
    DWORD cjData = GetRegionData(hrgn, 0, NULL), i;
    RGNDATA *pData = HeapAlloc(GetProcessHeap(), 0, cjData);
    RECT *prc = (RECT *)pData->Buffer;
    HRGN hrgnFrames = CreateRectRgn(0, 0, 0, 0), hrgnOuter, hrgnInner;

    GetRegionData(hrgn, cjData, pData);
    for (i = 0; i < pData->rdh.nCount; i++)
    {
        hrgnOuter = CreateRectRgnIndirect(&prc[i]);
        hrgnInner = CreateRectRgn(prc[i].left + cx, prc[i].top + cy, prc[i].right - cx, prc[i].bottom - cy);
        CombineRgn(hrgnOuter, hrgnOuter, hrgnInner, RGN_DIFF);
        CombineRgn(hrgnFrames, hrgnFrames, hrgnOuter, RGN_OR);
        DeleteObject(hrgnOuter);
        DeleteObject(hrgnInner);
    }

    HeapFree(GetProcessHeap(), 0, pData);
    return hrgnFrames;
}

/* The region transformed by hand: every rectangle as a polygon of its four transformed corners, in device coordinates */
static
HRGN
TransformByHand(HRGN hrgn, const XFORM *pxform)
{
    DWORD cjData = GetRegionData(hrgn, 0, NULL), i, k;
    RGNDATA *pData = HeapAlloc(GetProcessHeap(), 0, cjData);
    RECT *prc = (RECT *)pData->Buffer;
    POINT *ppt;
    INT *pcPoints;
    HRGN hrgnDevice;

    GetRegionData(hrgn, cjData, pData);
    ppt = HeapAlloc(GetProcessHeap(), 0, pData->rdh.nCount * 4 * sizeof(POINT));
    pcPoints = HeapAlloc(GetProcessHeap(), 0, pData->rdh.nCount * sizeof(INT));
    for (i = 0; i < pData->rdh.nCount; i++)
    {
        LONG ax[4] = { prc[i].left, prc[i].right, prc[i].right, prc[i].left };
        LONG ay[4] = { prc[i].top, prc[i].top, prc[i].bottom, prc[i].bottom };

        pcPoints[i] = 4;
        for (k = 0; k < 4; k++)
        {
            ppt[4 * i + k].x = (LONG)(ax[k] * pxform->eM11 + ay[k] * pxform->eM21 + pxform->eDx);
            ppt[4 * i + k].y = (LONG)(ax[k] * pxform->eM12 + ay[k] * pxform->eM22 + pxform->eDy);
        }
    }

    hrgnDevice = CreatePolyPolygonRgn(ppt, pcPoints, pData->rdh.nCount, WINDING);
    HeapFree(GetProcessHeap(), 0, pcPoints);
    HeapFree(GetProcessHeap(), 0, ppt);
    HeapFree(GetProcessHeap(), 0, pData);
    return hrgnDevice;
}

static
ULONG
CountDifferences(void)
{
    ULONG i, cDiff = 0;

    GdiFlush();
    for (i = 0; i < CX * CY; i++)
        cDiff += (pulTest[i] != pulRef[i]);
    return cDiff;
}

static
ULONG
CountPainted(PULONG pul)
{
    ULONG i, c = 0;

    for (i = 0; i < CX * CY; i++)
        c += ((pul[i] & 0xFFFFFF) != 0xFFFFFF);
    return c;
}

/* Each operation under the transform against the same operation on the region transformed by hand, without a transform */
static
void
Test_SafeShape(const XFORM *pxform, const char *pszName)
{
    HRGN hrgn = MakeSquares(6, 16, 40);
    HRGN hrgnFrames = MakeFrames(hrgn, 4, 2);
    HRGN hrgnDevice = TransformByHand(hrgn, pxform);
    HRGN hrgnDeviceFrames = TransformByHand(hrgnFrames, pxform);
    HBRUSH hbr = CreateSolidBrush(RGB(200, 40, 90));
    INT iOp;

    ok(hrgnDevice != NULL && hrgnDeviceFrames != NULL, "%s: CreatePolyPolygonRgn failed\n", pszName);

    for (iOp = 0; iOp < 4; iOp++)
    {
        BOOL bRet = FALSE;

        Clear(hdcTest);
        Clear(hdcRef);
        SelectObject(hdcTest, hbr);
        SelectObject(hdcRef, hbr);
        ok(SetWorldTransform(hdcTest, pxform), "%s: SetWorldTransform failed\n", pszName);

        switch (iOp)
        {
            case 0:
                bRet = FillRgn(hdcTest, hrgn, hbr);
                FillRgn(hdcRef, hrgnDevice, hbr);
                break;
            case 1:
                bRet = PaintRgn(hdcTest, hrgn);
                PaintRgn(hdcRef, hrgnDevice);
                break;
            case 2:
                bRet = FrameRgn(hdcTest, hrgn, hbr, 4, 2);
                FillRgn(hdcRef, hrgnDeviceFrames, hbr);
                break;
            case 3:
                bRet = InvertRgn(hdcTest, hrgn);
                InvertRgn(hdcRef, hrgnDevice);
                break;
        }

        ok(bRet == TRUE, "%s, operation %d: failed\n", pszName, iOp);
        ok(CountPainted(pulRef) > 2000, "%s, operation %d: the reference painted %lu pixels\n", pszName, iOp, CountPainted(pulRef));
        ok(CountDifferences() == 0, "%s, operation %d: %lu pixels differ from the reference\n", pszName, iOp, CountDifferences());
    }

    DeleteObject(hbr);
    DeleteObject(hrgnDeviceFrames);
    DeleteObject(hrgnDevice);
    DeleteObject(hrgnFrames);
    DeleteObject(hrgn);
}

/* Regions of many rectangles that a rotation or a shear squeezes into a few scan lines: every operation completes */
static
void
Test_DenseShapes(void)
{
    static const struct { FLOAT eM11, eM12, eM21, eM22; } aMatrix[] = {
        { 0.8660254f, 0.5f, -0.5f, 0.8660254f },           /* rotation by 30 degrees */
        { 0.25980762f, 0.15f, -0.15f, 0.25980762f },       /* the same, scaled by 0.3 */
        { 0.0086602540f, 0.005f, -0.005f, 0.0086602540f }, /* the same, scaled by 0.01 */
        { 0.05f, 0.0f, 0.025f, 0.05f },                   /* shear 0.5, scaled by 0.05 */
    };
    HBRUSH hbr = CreateSolidBrush(RGB(20, 40, 200));
    RGNDATA *pData = HeapAlloc(GetProcessHeap(), 0, sizeof(RGNDATAHEADER) + 4000 * sizeof(RECT));
    RECT *prc = (RECT *)pData->Buffer;
    INT iShape, iMatrix, iOp, i;

    for (iShape = 0; iShape < 2; iShape++)
    {
        DWORD cRects = iShape ? 4000 : 2000;
        HRGN hrgn;

        for (i = 0; i < (INT)cRects; i++)
        {
            if (iShape == 0)
                SetRect(&prc[i], i % 7, i, 40 + i % 5, i + 1); /* one rectangle per scan line */
            else
                SetRect(&prc[i], 2 * (i % 100), i / 100, 2 * (i % 100) + 1, i / 100 + 1); /* a grid of single pixels */
        }

        pData->rdh.dwSize = sizeof(RGNDATAHEADER);
        pData->rdh.iType = RDH_RECTANGLES;
        pData->rdh.nCount = cRects;
        pData->rdh.nRgnSize = cRects * sizeof(RECT);
        SetRectEmpty(&pData->rdh.rcBound);
        hrgn = ExtCreateRegion(NULL, sizeof(RGNDATAHEADER) + cRects * sizeof(RECT), pData);
        ok(hrgn != NULL, "shape %d: ExtCreateRegion failed\n", iShape);
        if (hrgn == NULL)
            continue;

        for (iMatrix = 0; iMatrix < (INT)_countof(aMatrix); iMatrix++)
        {
            XFORM xform = { aMatrix[iMatrix].eM11, aMatrix[iMatrix].eM12, aMatrix[iMatrix].eM21, aMatrix[iMatrix].eM22, 200.0f, 50.0f };

            for (iOp = 0; iOp < 4; iOp++)
            {
                BOOL bRet = FALSE;

                Clear(hdcTest);
                SelectObject(hdcTest, hbr);
                ok(SetWorldTransform(hdcTest, &xform), "SetWorldTransform failed\n");
                switch (iOp)
                {
                    case 0: bRet = FillRgn(hdcTest, hrgn, hbr); break;
                    case 1: bRet = PaintRgn(hdcTest, hrgn); break;
                    case 2: bRet = FrameRgn(hdcTest, hrgn, hbr, 3, 2); break;
                    case 3: bRet = InvertRgn(hdcTest, hrgn); break;
                }
                ok(bRet == TRUE, "shape %d, matrix %d, operation %d: failed\n", iShape, iMatrix, iOp);
            }
        }

        DeleteObject(hrgn);
    }

    HeapFree(GetProcessHeap(), 0, pData);
    DeleteObject(hbr);
}

START_TEST(RegionWorldTransform)
{
    static const XFORM xformRotate90 = { 0.0f, 1.0f, -1.0f, 0.0f, 300.0f, 20.0f };
    static const XFORM xformShear = { 1.0f, 0.0f, 0.5f, 1.0f, 20.0f, 20.0f };
    static const XFORM xformRotateShear = { 0.0f, 1.0f, -1.0f, 0.5f, 300.0f, 10.0f };

    hdcTest = CreateDibDC(&pulTest);
    hdcRef = CreateDibDC(&pulRef);
    if (hdcTest == NULL || hdcRef == NULL)
    {
        skip("Could not create the device contexts\n");
        return;
    }

    Test_SafeShape(&xformRotate90, "rotation by 90 degrees");
    Test_SafeShape(&xformShear, "shear");
    Test_SafeShape(&xformRotateShear, "rotation and shear");
    Test_DenseShapes();

    DeleteDC(hdcTest);
    DeleteDC(hdcRef);
}
