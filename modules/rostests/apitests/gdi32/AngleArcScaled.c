/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     AngleArc() under a mapping that scales and flips: the circle covers the device pixels of x-r to x+r
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The circle of AngleArc is one pixel wider and higher on the device than the box of x-r to x+r, whatever the mapping (as
 * measured on Windows 10 for MM_TEXT: 81 pixels across for a radius of 40). Here: MM_ANISOTROPIC with a scale of 3, the
 * circle of a radius of 10 (30 device pixels) around the logical point (20, 16) covers 61 device pixels across. The
 * extent asserted is that of the rule: to be confirmed by the oracle cell for the mapping (not measured yet). The pen has the
 * width 0: a pen of the width 1 is as wide as the scale on the device.
 */

#include "precomp.h"

#define BW 130
#define BH 110

static void Scan(const DWORD *bits, RECT *rc)
{
    int x, y;

    SetRect(rc, BW, BH, -1, -1);
    for (y = 0; y < BH; y++)
    {
        for (x = 0; x < BW; x++)
        {
            if (bits[y * BW + x] & 0xFFFFFF)
            {
                if (x < rc->left) rc->left = x;
                if (x > rc->right) rc->right = x;
                if (y < rc->top) rc->top = y;
                if (y > rc->bottom) rc->bottom = y;
            }
        }
    }
}

START_TEST(AngleArcScaled)
{
    BITMAPINFO bmi;
    DWORD *bits = NULL;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    RECT rc;
    int Flip;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = BW;
    bmi.bmiHeader.biHeight = -BH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!hdc || !hbmp || !bits)
    {
        skip("no bitmap\n");
        if (hbmp) DeleteObject(hbmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    hbmpOld = SelectObject(hdc, hbmp);
    hpen = CreatePen(PS_SOLID, 0, RGB(255, 255, 255)); /* width 0: one device pixel under any mapping */
    hpenOld = SelectObject(hdc, hpen);
    SetROP2(hdc, R2_COPYPEN);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 1, 1, NULL);

    for (Flip = 0; Flip < 2; Flip++)
    {
        int cy = Flip ? 52 : 48;

        if (Flip)
        {
            /* y runs upwards: device y = 100 - 3 * y */
            SetViewportExtEx(hdc, 3, -3, NULL);
            SetViewportOrgEx(hdc, 0, 100, NULL);
        }
        else
        {
            SetViewportExtEx(hdc, 3, 3, NULL);
            SetViewportOrgEx(hdc, 0, 0, NULL);
        }
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        MoveToEx(hdc, 20, 16, NULL);
        ok(AngleArc(hdc, 20, 16, 10, 0.0f, 360.0f), "AngleArc failed\n");
        GdiFlush();
        Scan(bits, &rc);
        ok(rc.left == 30 && rc.right == 90 && rc.top == cy - 30 && rc.bottom == cy + 30,
           "flip %d: extent %ld,%ld-%ld,%ld, expected 30,%d-90,%d\n", Flip, rc.left, rc.top, rc.right, rc.bottom,
           cy - 30, cy + 30);
    }

    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}
