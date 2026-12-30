/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The current position after ArcTo to an axis point of a box of even and odd width and height
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

static const struct
{
    RECT box;
    POINT end;
    POINT pos;
} g_cases[] =
{
    /* even width and height: top, bottom, right and left */
    { { 5, 10, 105, 70 }, { 55, 10 }, { 54, 10 } },
    { { 5, 10, 105, 70 }, { 55, 70 }, { 54, 69 } },
    { { 5, 10, 105, 70 }, { 105, 40 }, { 104, 39 } },
    { { 5, 10, 105, 70 }, { 5, 40 }, { 5, 39 } },
    /* odd width: top and bottom */
    { { 5, 10, 106, 70 }, { 55, 10 }, { 54, 10 } },
    { { 5, 10, 106, 70 }, { 55, 70 }, { 54, 69 } },
    /* odd height: left and right */
    { { 5, 10, 105, 71 }, { 5, 40 }, { 5, 39 } },
    { { 5, 10, 105, 71 }, { 105, 40 }, { 104, 39 } },
};

static void TestDC(HDC hdc, const char *what)
{
    static const POINT starts[] = { { 200, 40 }, { 20, -100 } };
    static const int directions[] = { AD_COUNTERCLOCKWISE, AD_CLOCKWISE };
    UINT i, j, k;

    for (i = 0; i < ARRAYSIZE(g_cases); i++)
    {
        const RECT *box = &g_cases[i].box;

        for (j = 0; j < ARRAYSIZE(directions); j++)
        {
            for (k = 0; k < ARRAYSIZE(starts); k++)
            {
                POINT pt = { -1, -1 };

                SetArcDirection(hdc, directions[j]);
                MoveToEx(hdc, 0, 0, NULL);
                ok(ArcTo(hdc, box->left, box->top, box->right, box->bottom, starts[k].x, starts[k].y,
                         g_cases[i].end.x, g_cases[i].end.y),
                   "%s: ArcTo %u failed\n", what, i);
                GetCurrentPositionEx(hdc, &pt);
                ok(pt.x == g_cases[i].pos.x && pt.y == g_cases[i].pos.y,
                   "%s: case %u direction %d start %u: position (%ld,%ld), expected (%ld,%ld)\n", what, i,
                   directions[j], k, pt.x, pt.y, g_cases[i].pos.x, g_cases[i].pos.y);
            }
        }
    }
}

START_TEST(ArcToPosition)
{
    HDC hdc, hdcEmf;
    HBITMAP hbm;
    HGDIOBJ hOld;
    HDC hdcScreen = GetDC(NULL);

    hdc = CreateCompatibleDC(hdcScreen);
    hbm = CreateCompatibleBitmap(hdcScreen, 120, 90);
    hOld = SelectObject(hdc, hbm);
    TestDC(hdc, "memory DC");
    SelectObject(hdc, hOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    ReleaseDC(NULL, hdcScreen);

    hdcEmf = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    ok(hdcEmf != NULL, "CreateEnhMetaFileW failed\n");
    if (hdcEmf)
    {
        TestDC(hdcEmf, "metafile DC");
        DeleteEnhMetaFile(CloseEnhMetaFile(hdcEmf));
    }
}
