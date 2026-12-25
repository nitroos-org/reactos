/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ScrollDC returns the update region in device units and the update rectangle in logical units
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) with a memory DC.
 */

#include "precomp.h"

#define W 300
#define H 200

typedef struct
{
    int dx, dy;
    RECT device; /* what is not covered by the moved pixels */
    int complexity;
} SCROLL;

static void Test(HDC hdc, const char *name, const SCROLL *scroll, int count, int scale, int orgx, int orgy)
{
    HRGN hrgn = CreateRectRgn(0, 0, 0, 0);
    RECT rc, box, want;
    int i, complexity;

    for (i = 0; i < count; i++)
    {
        want = scroll[i].device;
        want.left = want.left / scale + orgx;
        want.right = want.right / scale + orgx;
        want.top = want.top / scale + orgy;
        want.bottom = want.bottom / scale + orgy;

        SetRect(&rc, -1, -1, -1, -1);
        ok(ScrollDC(hdc, scroll[i].dx / scale, scroll[i].dy / scale, NULL, NULL, hrgn, &rc), "%s: ScrollDC failed\n", name);
        complexity = GetRgnBox(hrgn, &box);
        ok(complexity == scroll[i].complexity, "%s by %d,%d: region %d\n", name, scroll[i].dx, scroll[i].dy, complexity);
        ok(EqualRect(&box, &scroll[i].device), "%s by %d,%d: region box %s, expected %s\n", name, scroll[i].dx, scroll[i].dy,
           wine_dbgstr_rect(&box), wine_dbgstr_rect(&scroll[i].device));
        ok(EqualRect(&rc, &want), "%s by %d,%d: update rectangle %s, expected %s\n", name, scroll[i].dx, scroll[i].dy,
           wine_dbgstr_rect(&rc), wine_dbgstr_rect(&want));
    }
    DeleteObject(hrgn);
}

START_TEST(ScrollDCUnits)
{
    static const SCROLL scroll[] =
    {
        { -2, 0, { W - 2, 0, W, H }, SIMPLEREGION },
        { 0, -2, { 0, H - 2, W, H }, SIMPLEREGION },
        { 2, 0, { 0, 0, 2, H }, SIMPLEREGION },
        { 0, 2, { 0, 0, W, 2 }, SIMPLEREGION },
        { 50, 0, { 0, 0, 50, H }, SIMPLEREGION },
        { 0, -50, { 0, H - 50, W, H }, SIMPLEREGION },
        { -50, 20, { 0, 0, W, H }, COMPLEXREGION },
        { W, 0, { 0, 0, W, H }, SIMPLEREGION },
        { 0, -5000, { 0, 0, W, H }, SIMPLEREGION },
    };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    void *bits;
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ hbmOld = SelectObject(hdc, hbm);

    ok(hbm != NULL, "No bitmap\n");
    Test(hdc, "no transform", scroll, _countof(scroll), 1, 0, 0);

    /* The bitmap begins at 20,-30 */
    SetViewportOrgEx(hdc, -20, 30, NULL);
    Test(hdc, "origin -20,30", scroll, _countof(scroll), 1, 20, -30);
    SetViewportOrgEx(hdc, 0, 0, NULL);

    /* Two pixels for a unit */
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 1, 1, NULL);
    SetViewportExtEx(hdc, 2, 2, NULL);
    Test(hdc, "scale 2", scroll, _countof(scroll), 2, 0, 0);

    SetMapMode(hdc, MM_TEXT);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}
