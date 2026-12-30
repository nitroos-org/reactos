/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ScaleViewportExtEx and ScaleWindowExtEx: the extents that come out
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* All products and all results fit into a LONG */
static const struct
{
    SIZE size;
    int xNum, xDenom, yNum, yDenom;
    SIZE result;
} s_Tests[] =
{
    { { 100, 50 }, 3, 2, 2, 5, { 150, 20 } },
    { { 100, 50 }, 1, 1, 1, 1, { 100, 50 } },
    { { 100, -50 }, -3, 2, 2, -5, { -150, 20 } },
    { { 7, -7 }, 1, 2, 1, 2, { 3, -3 } },
    { { MAXLONG, -MAXLONG }, 1, 1, 1, 1, { MAXLONG, -MAXLONG } },
    { { MAXLONG, -MAXLONG }, -1, 1, 1, -1, { -MAXLONG, MAXLONG } },
    { { MAXLONG, -MAXLONG }, 1, 7, 1, 7, { MAXLONG / 7, -MAXLONG / 7 } },
    { { 1, -1 }, MAXLONG, 1, MAXLONG, -1, { MAXLONG, MAXLONG } },
    { { 0x40000000, -0x40000000 }, -2, 1, 2, 1, { MINLONG, MINLONG } },
    { { 0x40000000, -0x40000000 }, -2, 2, 2, 2, { -0x40000000, -0x40000000 } },
};

typedef BOOL (WINAPI *PFN_SET)(HDC, int, int, LPSIZE);
typedef BOOL (WINAPI *PFN_GET)(HDC, LPSIZE);
typedef BOOL (WINAPI *PFN_SCALE)(HDC, int, int, int, int, LPSIZE);

static void Test(PCSTR pszName, PFN_SET pfnSet, PFN_GET pfnGet, PFN_SCALE pfnScale)
{
    HDC hdc = CreateCompatibleDC(NULL);
    SIZE size;
    BOOL ret;
    UINT i;

    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    SetMapMode(hdc, MM_ANISOTROPIC);
    for (i = 0; i < _countof(s_Tests); i++)
    {
        ret = pfnSet(hdc, s_Tests[i].size.cx, s_Tests[i].size.cy, NULL);
        ok(ret == TRUE, "%s %u: the extents were not set\n", pszName, i);
        ret = pfnScale(hdc, s_Tests[i].xNum, s_Tests[i].xDenom, s_Tests[i].yNum, s_Tests[i].yDenom, NULL);
        ok(ret == TRUE, "%s %u: returned %d\n", pszName, i, ret);
        size.cx = size.cy = 0;
        ret = pfnGet(hdc, &size);
        ok(ret == TRUE, "%s %u: no extents\n", pszName, i);
        ok(size.cx == s_Tests[i].result.cx && size.cy == s_Tests[i].result.cy, "%s %u: %ld,%ld, expected %ld,%ld\n",
           pszName, i, size.cx, size.cy, s_Tests[i].result.cx, s_Tests[i].result.cy);
    }
    DeleteDC(hdc);
}

START_TEST(ScaleExtents)
{
    Test("Window", SetWindowExtEx, GetWindowExtEx, ScaleWindowExtEx);
    Test("Viewport", SetViewportExtEx, GetViewportExtEx, ScaleViewportExtEx);
}
