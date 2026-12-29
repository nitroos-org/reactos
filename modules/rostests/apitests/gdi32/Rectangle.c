/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for Rectangle
 * PROGRAMMERS:     Jérôme Gardou
 */

#include "precomp.h"

void Test_Rectangle(void)
{
    HDC hdc;
    HBITMAP hBmp;
    BOOL ret;
    HBRUSH hBrush;
    HPEN hPen;
    COLORREF color;

    hdc = CreateCompatibleDC(NULL);
    ok(hdc != NULL, "Failed to create the DC!\n");
    hBmp = CreateCompatibleBitmap(hdc, 4, 4);
    ok(hBmp != NULL, "Failed to create the Bitmap!\n");
    hBmp = SelectObject(hdc, hBmp);
    ok(hBmp != NULL, "Failed to select the Bitmap!\n");

    hBrush = CreateSolidBrush(RGB(0, 0, 0));
    ok(hBrush != NULL, "Failed to create a solid brush!\n");
    hBrush = SelectObject(hdc, hBrush);
    ok(hBrush != NULL, "Failed to select the brush!\n");

    /* Blank the bitmap */
    ret = BitBlt(hdc, 0, 0, 4, 4, NULL, 0, 0, WHITENESS);
    ok(ret, "BitBlt failed to blank the bitmap!\n");

    /* Try inverted rectangle coordinates */
    ret = Rectangle(hdc, 0, 2, 2, 0);
    ok(ret, "Rectangle failed!");
    color = GetPixel(hdc, 0, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 0, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 0);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 1, 1);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);

    ret = BitBlt(hdc, 0, 0, 4, 4, NULL, 0, 0, WHITENESS);
    ok(ret, "BitBlt failed to blank the bitmap!\n");
    /* Try well ordered rectangle coordinates */
    ret = Rectangle(hdc, 0, 0, 2, 2);
    ok(ret, "Rectangle failed!");
    color = GetPixel(hdc, 0, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 0, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 0);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 1, 1);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);

    /* tests with NULL pen */
    hPen = SelectObject(hdc, GetStockObject(NULL_PEN));

    /* Blank the bitmap */
    ret = BitBlt(hdc, 0, 0, 4, 4, NULL, 0, 0, WHITENESS);
    ok(ret, "BitBlt failed to blank the bitmap!\n");

    ret = Rectangle(hdc, 0, 0, 3, 3);
    ok(ret, "Rectangle failed!");
    color = GetPixel(hdc, 0, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 0, 2);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 0);
    ok( color == RGB(255, 255, 255), "Expected 0x00FFFFFF, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 1, 1);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);

    SelectObject(hdc, hPen);

    /* Same tests with GM_ADVANCED */
    ok(SetGraphicsMode(hdc, GM_ADVANCED) == GM_COMPATIBLE, "Default mode for the DC is not GM_COMPATIBLE.\n");

    /* Blank the bitmap */
    ret = BitBlt(hdc, 0, 0, 4, 4, NULL, 0, 0, WHITENESS);
    ok(ret, "BitBlt failed to blank the bitmap!\n");

    /* Try inverted rectangle coordinates */
    ret = Rectangle(hdc, 0, 2, 2, 0);
    ok(ret, "Rectangle failed!");
    color = GetPixel(hdc, 0, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 2);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 0, 2);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 1, 1);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);

    ret = BitBlt(hdc, 0, 0, 4, 4, NULL, 0, 0, WHITENESS);
    ok(ret, "BitBlt failed to blank the bitmap!\n");
    /* Try well ordered rectangle coordinates */
    ret = Rectangle(hdc, 0, 0, 2, 2);
    ok(ret, "Rectangle failed!");
    color = GetPixel(hdc, 0, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 2);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 0, 2);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 2, 0);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);
    color = GetPixel(hdc, 1, 1);
    ok( color == RGB(0, 0, 0), "Expected 0, got 0x%08x\n", (UINT)color);


    hBmp = SelectObject(hdc, hBmp);
    hBrush = SelectObject(hdc, hBrush);
    DeleteObject(hBmp);
    DeleteObject(hBrush);
    DeleteDC(hdc);
}

/* Where the outline and the inside of a rectangle begin and end along one line of pixels */
static void ok_edges_(int line, const DWORD *pixels, int count, int step, const int *expected)
{
    const DWORD pen = 0xff0000, fill = 0xffffff;
    int found[4] = { -1, -1, -1, -1 }, i;

    for (i = 0; i < count; i++)
    {
        DWORD color = pixels[i * step] & 0xffffff;

        if (color == pen && found[0] < 0) found[0] = i;
        if (color == pen) found[3] = i;
        if (color == fill && found[1] < 0) found[1] = i;
        if (color == fill) found[2] = i;
    }
    ok_(__FILE__, line)(!memcmp(found, expected, sizeof(found)), "Outline %d to %d, inside %d to %d, expected %d to %d, %d to %d\n",
                        found[0], found[3], found[1], found[2], expected[0], expected[3], expected[1], expected[2]);
}

/* The middle of a wide pen goes over the pixels that a pen of one pixel draws. Measured on Windows 10 (19045): a solid pen
 * of 3 in these seven setups; along the row and the column the corners of the outline do not matter */
static void Test_WidePen(void)
{
    enum { WIDTH = 40, HEIGHT = 14 };
    static const struct
    {
        int mode;
        SIZE window, viewport;
        POINT origin;
        XFORM world;
        int x[4], y[4]; /* along row 6 and along column "column" */
        int column;
    } cases[] =
    {
        { GM_COMPATIBLE, { 1, 1 }, { 1, 1 }, { 0, 0 }, { 1, 0, 0, 1, 0, 0 }, { 2, 5, 11, 14 }, { 1, 4, 8, 11 }, 8 },
        { GM_COMPATIBLE, { 1, 1 }, { 2, 1 }, { 0, 0 }, { 1, 0, 0, 1, 0, 0 }, { 3, 9, 23, 29 }, { 1, 4, 8, 11 }, 16 },
        { GM_COMPATIBLE, { 2, 1 }, { 1, 1 }, { 0, 0 }, { 1, 0, 0, 1, 0, 0 }, { 1, 3, 4, 6 }, { 1, 4, 8, 11 }, 3 },
        { GM_COMPATIBLE, { 1, 1 }, { -1, 1 }, { 30, 0 }, { 1, 0, 0, 1, 0, 0 }, { 15, 18, 24, 27 }, { 1, 4, 8, 11 }, 21 },
        { GM_ADVANCED, { 1, 1 }, { 1, 1 }, { 0, 0 }, { 1, 0, 0, 1, 0, 0 }, { 2, 5, 12, 15 }, { 1, 4, 9, 12 }, 8 },
        { GM_ADVANCED, { 1, 1 }, { 1, 1 }, { 0, 0 }, { 2, 0, 0, 1, 1, 0 }, { 4, 10, 25, 31 }, { 1, 4, 9, 12 }, 17 },
        { GM_ADVANCED, { 1, 1 }, { 1, 1 }, { 0, 0 }, { -1, 0, 0, 1, 30, 0 }, { 15, 18, 25, 28 }, { 1, 4, 9, 12 }, 21 },
    };
    BITMAPINFO info = { { sizeof(info.bmiHeader), WIDTH, -HEIGHT, 1, 32, BI_RGB } };
    DWORD *pixels;
    HBITMAP bitmap;
    HPEN pen;
    HDC hdc;
    BOOL ret;
    UINT i;

    pen = CreatePen(PS_SOLID, 3, RGB(255, 0, 0));
    bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    ok(bitmap != NULL, "No bitmap\n");
    if (!bitmap) return;

    for (i = 0; i < _countof(cases); i++)
    {
        winetest_push_context("Case %u", i);
        hdc = CreateCompatibleDC(NULL);
        SelectObject(hdc, bitmap);
        SelectObject(hdc, pen);
        SelectObject(hdc, GetStockObject(WHITE_BRUSH));
        PatBlt(hdc, 0, 0, WIDTH, HEIGHT, BLACKNESS);
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, cases[i].window.cx, cases[i].window.cy, NULL);
        SetViewportExtEx(hdc, cases[i].viewport.cx, cases[i].viewport.cy, NULL);
        SetWindowOrgEx(hdc, cases[i].origin.x, cases[i].origin.y, NULL);
        SetGraphicsMode(hdc, cases[i].mode);
        if (cases[i].mode == GM_ADVANCED) SetWorldTransform(hdc, &cases[i].world);
        ret = Rectangle(hdc, 3, 2, 14, 11);
        ok(ret == TRUE, "Rectangle failed\n");
        GdiFlush();
        ok_edges_(__LINE__, pixels + 6 * WIDTH, WIDTH, 1, cases[i].x);
        ok_edges_(__LINE__, pixels + cases[i].column, HEIGHT, WIDTH, cases[i].y);
        DeleteDC(hdc);
        winetest_pop_context();
    }
    DeleteObject(bitmap);
    DeleteObject(pen);
}

START_TEST(Rectangle)
{
    Test_Rectangle();
    Test_WidePen();
}
