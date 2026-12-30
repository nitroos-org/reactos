/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the right-to-left layout of a memory DC: coordinates, and what each way of drawing covers
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

enum { W = 40, H = 14 };

static HBITMAP s_canvas;
static DWORD *s_bits;

/* One letter for a pixel */
static char Letter(DWORD pixel)
{
    pixel &= 0xffffff;
    return pixel == 0 ? '.' : pixel == 0xffffff ? '#' : pixel == 0xff0000 ? 'r' : pixel == 0x0000ff ? 'b' : '+';
}

static void Row(int y, char *line)
{
    int x;

    GdiFlush();
    for (x = 0; x < W; x++)
        line[x] = Letter(s_bits[y * W + x]);
    line[W] = 0;
}

static HDC NewDC(DWORD layout)
{
    HDC hdc = CreateCompatibleDC(NULL);

    SelectObject(hdc, s_canvas);
    PatBlt(hdc, 0, 0, W, H, BLACKNESS);
    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    SelectObject(hdc, GetStockObject(WHITE_PEN));
    SetLayout(hdc, layout);
    return hdc;
}

static HBITMAP NewBitmap(int width, int height, void **pixels)
{
    BITMAPINFO info;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    return CreateDIBSection(NULL, &info, DIB_RGB_COLORS, pixels, NULL, 0);
}

/* Where 10,5 goes in both directions, the origin on the device, and the box of the whole canvas */
static void Check(int line, HDC hdc, int x0, int x, int y, int lx, int ly, int left, int top, int right, int bottom)
{
    POINT device[2] = { { 0, 0 }, { 10, 5 } };
    POINT logical = { 10, 5 };
    RECT box = { -1, -1, -1, -1 };

    LPtoDP(hdc, device, 2);
    DPtoLP(hdc, &logical, 1);
    GetClipBox(hdc, &box);
    ok_(__FILE__, line)(device[0].x == x0, "0 is at %ld, expected %d\n", device[0].x, x0);
    ok_(__FILE__, line)(device[1].x == x && device[1].y == y, "10,5 is at %ld,%ld, expected %d,%d\n", device[1].x, device[1].y,
                        x, y);
    ok_(__FILE__, line)(logical.x == lx && logical.y == ly, "The pixel 10,5 is %ld,%ld, expected %d,%d\n", logical.x, logical.y,
                        lx, ly);
    ok_(__FILE__, line)(box.left == left && box.top == top && box.right == right && box.bottom == bottom,
                        "The clip box is %ld,%ld,%ld,%ld, expected %d,%d,%d,%d\n", box.left, box.top, box.right, box.bottom,
                        left, top, right, bottom);
}

static void Coordinates(void)
{
    POINT point;
    SIZE size;
    HDC hdc;

    hdc = NewDC(LAYOUT_RTL);
    Check(__LINE__, hdc, 39, 29, 5, 29, 5, 0, 0, 40, 14);
    ok_int(GetMapMode(hdc), MM_ANISOTROPIC);
    ok_int(GetTextAlign(hdc), TA_LEFT);
    ok(GetWindowExtEx(hdc, &size) && size.cx == 1 && size.cy == 1, "The window extent is %ld,%ld\n", size.cx, size.cy);
    SetWindowOrgEx(hdc, 5, 3, NULL);
    Check(__LINE__, hdc, 44, 34, 2, 34, 8, 5, 3, 45, 17);
    OffsetWindowOrgEx(hdc, 2, 1, &point);
    ok(point.x == 5 && point.y == 3, "The old origin is %ld,%ld\n", point.x, point.y);
    Check(__LINE__, hdc, 46, 36, 1, 36, 9, 7, 4, 47, 18);
    SetWindowOrgEx(hdc, 5, 3, NULL);
    SetLayout(hdc, 0);
    Check(__LINE__, hdc, -5, 5, 2, 15, 8, 5, 3, 45, 17);
    DeleteDC(hdc);

    hdc = NewDC(LAYOUT_RTL);
    SetViewportOrgEx(hdc, 5, 3, NULL);
    Check(__LINE__, hdc, 34, 24, 8, 24, 2, -5, -3, 35, 11);
    OffsetViewportOrgEx(hdc, 2, 1, &point);
    ok(point.x == 5 && point.y == 3, "The old origin is %ld,%ld\n", point.x, point.y);
    Check(__LINE__, hdc, 32, 22, 9, 22, 1, -7, -4, 33, 10);
    SetLayout(hdc, 0);
    Check(__LINE__, hdc, 7, 17, 9, 3, 1, -7, -4, 33, 10);
    DeleteDC(hdc);

    /* The origins from before the layout */
    hdc = NewDC(0);
    SetWindowOrgEx(hdc, 5, 3, NULL);
    SetViewportOrgEx(hdc, 7, 2, NULL);
    SetLayout(hdc, LAYOUT_RTL);
    Check(__LINE__, hdc, 37, 27, 4, 27, 6, -2, 1, 38, 15);
    DeleteDC(hdc);

    /* Extents */
    hdc = NewDC(LAYOUT_RTL);
    SetWindowExtEx(hdc, 2, 2, NULL);
    Check(__LINE__, hdc, 39, 34, 3, 58, 10, -1, 0, 79, 28);
    SetViewportExtEx(hdc, 6, 4, NULL);
    Check(__LINE__, hdc, 39, 9, 10, 10, 3, 1, 0, 14, 7);
    SetWindowExtEx(hdc, 6, 4, NULL);
    SetViewportExtEx(hdc, 12, 12, NULL);
    Check(__LINE__, hdc, 38, 18, 15, 14, 2, 0, 0, 20, 5);
    SetWindowOrgEx(hdc, 4, 0, NULL);
    Check(__LINE__, hdc, 46, 26, 15, 18, 2, 4, 0, 24, 5);
    DeleteDC(hdc);

    /* The bitmap is selected afterwards */
    hdc = CreateCompatibleDC(NULL);
    SetLayout(hdc, LAYOUT_RTL);
    Check(__LINE__, hdc, 0, -10, 5, -10, 5, 0, 0, 1, 1);
    SelectObject(hdc, s_canvas);
    Check(__LINE__, hdc, 39, 29, 5, 29, 5, 0, 0, 40, 14);
    SaveDC(hdc);
    SetLayout(hdc, 0);
    Check(__LINE__, hdc, 0, 10, 5, 10, 5, 0, 0, 40, 14);
    RestoreDC(hdc, -1);
    Check(__LINE__, hdc, 39, 29, 5, 29, 5, 0, 0, 40, 14);
    DeleteDC(hdc);
}

/* A picture that is not symmetrical, 12 x 8 */
static HDC Source(DWORD layout)
{
    HDC hdc = CreateCompatibleDC(NULL);
    void *pixels;
    int i;

    SelectObject(hdc, NewBitmap(12, 8, &pixels));
    for (i = 0; i < 8; i++)
    {
        SetPixel(hdc, i, i, RGB(255, 255, 255));
        SetPixel(hdc, 0, i, RGB(255, 0, 0));
        SetPixel(hdc, i, 7, RGB(0, 0, 255));
    }
    SetLayout(hdc, layout);
    return hdc;
}

static void DeleteSource(HDC hdc)
{
    HGDIOBJ bitmap = GetCurrentObject(hdc, OBJ_BITMAP);

    DeleteDC(hdc);
    DeleteObject(bitmap);
}

/* The ways of drawing whose mirrored picture is the mirror image of the plain one */
static const char *const s_ways[] =
{
    "SetPixel", "LineTo", "Polyline", "Rectangle", "RoundRect", "PatBlt", "FillRect", "FrameRect", "InvertRect",
    "SelectClipRgn", "IntersectClipRect", "ExcludeClipRect", "StrokePath", "ExtFloodFill", "ExtTextOut", "StretchDIBits",
    "BitBlt", "BitBlt from a mirrored DC", "MaskBlt", "AlphaBlend"
};

static void Draw(HDC hdc, int way)
{
    static const POINT triangle[3] = { { 3, 2 }, { 15, 4 }, { 5, 11 } };
    static const RECT box = { 3, 2, 14, 11 };
    static const WORD pattern[8] = { 0x7f, 0x3f, 0x1f, 0x0f, 0xff, 0xff, 0xff, 0xff };
    static const BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, 0 };
    HRGN region = CreateRectRgn(3, 2, 14, 11);
    HBRUSH white = GetStockObject(WHITE_BRUSH);
    HBITMAP mask;
    HDC source = Source(way == 17 ? LAYOUT_RTL : 0);

    switch (way)
    {
        case 0:
            SetPixel(hdc, 3, 2, RGB(255, 255, 255));
            break;
        case 1:
            MoveToEx(hdc, 3, 2, NULL);
            LineTo(hdc, 14, 8);
            break;
        case 2:
            Polyline(hdc, triangle, 3);
            break;
        case 3:
            Rectangle(hdc, 3, 2, 14, 11);
            break;
        case 4:
            RoundRect(hdc, 3, 2, 18, 11, 6, 6);
            break;
        case 5:
            PatBlt(hdc, 3, 2, 11, 9, PATCOPY);
            break;
        case 6:
            FillRect(hdc, &box, white);
            break;
        case 7:
            FrameRect(hdc, &box, white);
            break;
        case 8:
            InvertRect(hdc, &box);
            break;
        case 9:
            SelectClipRgn(hdc, region);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            break;
        case 10:
            IntersectClipRect(hdc, 3, 2, 14, 11);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            break;
        case 11:
            ExcludeClipRect(hdc, 3, 2, 14, 11);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            break;
        case 12:
            BeginPath(hdc);
            Polygon(hdc, triangle, 3);
            EndPath(hdc);
            StrokePath(hdc);
            break;
        case 13:
            SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, 3, 2, 14, 11);
            SelectObject(hdc, GetStockObject(GRAY_BRUSH));
            ExtFloodFill(hdc, 5, 5, RGB(0, 0, 0), FLOODFILLSURFACE);
            break;
        case 14:
            SetBkColor(hdc, RGB(0, 0, 255));
            ExtTextOutA(hdc, 0, 0, ETO_OPAQUE, &box, "", 0, NULL);
            break;
        case 15:
        {
            BITMAPINFO info;
            DWORD pixels[12];
            int i;

            memset(&info, 0, sizeof(info));
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = 4;
            info.bmiHeader.biHeight = -3;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            for (i = 0; i < 12; i++)
                pixels[i] = i % 4 == 0 ? 0xff0000 : i < 4 ? 0x0000ff : 0xffffff;
            StretchDIBits(hdc, 3, 2, 12, 9, 0, 0, 4, 3, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
            break;
        }
        case 16:
            BitBlt(hdc, 3, 2, 12, 8, source, 0, 0, SRCCOPY);
            break;
        case 17:
            BitBlt(hdc, 3, 2, 8, 8, source, 0, 0, SRCCOPY);
            break;
        case 18:
            mask = CreateBitmap(8, 8, 1, 1, pattern);
            MaskBlt(hdc, 3, 2, 8, 8, source, 0, 0, mask, 0, 0, MAKEROP4(SRCCOPY, BLACKNESS));
            DeleteObject(mask);
            break;
        case 19:
            GdiAlphaBlend(hdc, 3, 2, 12, 8, source, 0, 0, 12, 8, blend);
            break;
    }
    DeleteSource(source);
    DeleteObject(region);
}

static void Pictures(void)
{
    static const int origins[] = { 0, 2 };
    char plain[H][W + 1], line[W + 1], swap;
    unsigned int way, origin;
    int x, y, wrong, inked;
    HDC hdc;

    for (way = 0; way < _countof(s_ways); way++)
    {
        for (origin = 0; origin < _countof(origins); origin++)
        {
            hdc = NewDC(0);
            SetViewportOrgEx(hdc, origins[origin], 0, NULL);
            Draw(hdc, way);
            for (y = 0; y < H; y++)
                Row(y, plain[y]);
            DeleteDC(hdc);

            hdc = NewDC(LAYOUT_RTL);
            SetViewportOrgEx(hdc, origins[origin], 0, NULL);
            Draw(hdc, way);
            for (y = 0, wrong = 0, inked = 0; y < H; y++)
            {
                Row(y, line);
                for (x = 0; x < W / 2; x++)
                {
                    swap = plain[y][x];
                    plain[y][x] = plain[y][W - 1 - x];
                    plain[y][W - 1 - x] = swap;
                }
                if (strcmp(plain[y], line) != 0 && !wrong++)
                    trace("%s, row %d: %s, expected %s\n", s_ways[way], y, line, plain[y]);
                inked += strspn(line, ".") != W;
            }
            DeleteDC(hdc);
            ok(wrong == 0, "%s, viewport origin %d: %d rows are not the mirrored ones\n", s_ways[way], origins[origin], wrong);
            ok(inked != 0, "%s: nothing is drawn\n", s_ways[way]);
        }
    }
}

static void CheckRow(int line, HDC hdc, int y, const char *expected)
{
    char row[W + 1];

    Row(y, row);
    ok_(__FILE__, line)(strcmp(row, expected) == 0, "Row %d: %s, expected %s\n", y, row, expected);
    DeleteDC(hdc);
}

/* The ways that keep the order of the columns, or whose edges are not the mirrored ones */
static void Exceptions(void)
{
    static const POINT triangle[3] = { { 3, 2 }, { 15, 4 }, { 5, 11 } };
    TRIVERTEX corners[2] = { { 3, 2, 0, 0, 0, 0 }, { 14, 11, 0xff00, 0, 0, 0 } };
    GRADIENT_RECT gradient = { 0, 1 };
    BITMAPINFO info;
    DWORD pixels[4] = { 0xff0000, 0x0000ff, 0x0000ff, 0x0000ff };
    HDC source = Source(0);
    HRGN region;
    RECT box;
    HDC hdc;

    hdc = NewDC(LAYOUT_RTL);
    BitBlt(hdc, 3, 2, 12, 8, source, 0, 0, SRCCOPY | NOMIRRORBITMAP);
    CheckRow(__LINE__, hdc, 5, "........................r..#............");

    hdc = NewDC(LAYOUT_RTL);
    SetViewportOrgEx(hdc, 2, 0, NULL);
    BitBlt(hdc, 3, 2, 12, 8, source, 0, 0, SRCCOPY | NOMIRRORBITMAP);
    CheckRow(__LINE__, hdc, 5, "..........................r..#..........");

    hdc = NewDC(LAYOUT_RTL);
    SetWindowOrgEx(hdc, 2, 0, NULL);
    BitBlt(hdc, 3, 2, 12, 8, source, 0, 0, SRCCOPY | NOMIRRORBITMAP);
    CheckRow(__LINE__, hdc, 5, "........................r..#............");

    hdc = NewDC(LAYOUT_RTL);
    GdiTransparentBlt(hdc, 3, 2, 12, 8, source, 0, 0, 12, 8, RGB(0, 0, 255));
    CheckRow(__LINE__, hdc, 5, ".........................r..#...........");

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = 4;
    info.bmiHeader.biHeight = -1;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    hdc = NewDC(LAYOUT_RTL);
    SetDIBitsToDevice(hdc, 3, 2, 4, 1, 0, 0, 0, 1, pixels, &info, DIB_RGB_COLORS);
    CheckRow(__LINE__, hdc, 2, ".................................rbbb...");

    /* The dark side is the right one */
    hdc = NewDC(LAYOUT_RTL);
    GdiGradientFill(hdc, corners, 2, &gradient, 1, GRADIENT_FILL_RECT_H);
    GdiFlush();
    ok(GetRValue(GetPixel(hdc, 4, 5)) < 0x40 && GetRValue(GetPixel(hdc, 12, 5)) > 0xa0, "The gradient is not mirrored\n");
    ok((s_bits[5 * W + 27] & 0xff0000) > (s_bits[5 * W + 35] & 0xff0000), "The gradient is not mirrored on the device\n");
    ok_hex(s_bits[5 * W + 25] & 0xffffff, 0);
    DeleteDC(hdc);

    hdc = NewDC(LAYOUT_RTL);
    region = CreatePolygonRgn(triangle, 3, WINDING);
    PaintRgn(hdc, region);
    DeleteObject(region);
    CheckRow(__LINE__, hdc, 4, "........................###########.....");

    hdc = NewDC(LAYOUT_RTL);
    BeginPath(hdc);
    Polygon(hdc, triangle, 3);
    EndPath(hdc);
    FillPath(hdc);
    CheckRow(__LINE__, hdc, 4, "........................############....");

    /* The clip region counts from the right side as well */
    hdc = NewDC(LAYOUT_RTL);
    region = CreateRectRgn(0, 0, 1, 1);
    IntersectClipRect(hdc, 3, 2, 14, 11);
    ok_int(GetClipRgn(hdc, region), 1);
    GetRgnBox(region, &box);
    ok(box.left == 3 && box.top == 2 && box.right == 14 && box.bottom == 11, "The region is %ld,%ld,%ld,%ld\n", box.left,
       box.top, box.right, box.bottom);
    GetClipBox(hdc, &box);
    ok(box.left == 3 && box.right == 14, "The clip box is %ld to %ld\n", box.left, box.right);
    ok(PtVisible(hdc, 5, 5), "5,5 is not visible\n");
    ok(!PtVisible(hdc, 30, 5), "30,5 is visible\n");
    SetLayout(hdc, 0);
    ok_int(GetClipRgn(hdc, region), 1);
    GetRgnBox(region, &box);
    ok(box.left == 26 && box.right == 37, "The region is %ld to %ld without the layout\n", box.left, box.right);
    DeleteObject(region);
    DeleteDC(hdc);

    DeleteSource(source);
}

/* The layout together with extents, a world transform, or the order of the columns kept for all copies */
static HDC NewScaledDC(int setup)
{
    static const XFORM twice = { 2.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f };
    static const XFORM turned = { -1.0f, 0.0f, 0.0f, 1.0f, 30.0f, 0.0f };
    HDC hdc = NewDC(setup == 6 ? LAYOUT_RTL | LAYOUT_BITMAPORIENTATIONPRESERVED : LAYOUT_RTL);

    if (setup == 4 || setup == 5) SetGraphicsMode(hdc, GM_ADVANCED);
    if (setup >= 1 && setup <= 3) SetMapMode(hdc, MM_ANISOTROPIC);
    if (setup == 1) SetViewportExtEx(hdc, 2, 1, NULL);
    if (setup == 2) SetWindowExtEx(hdc, 2, 1, NULL);
    if (setup == 3)
    {
        SetViewportExtEx(hdc, -1, 1, NULL);
        SetWindowOrgEx(hdc, 30, 0, NULL);
    }
    if (setup == 4) SetWorldTransform(hdc, &twice);
    if (setup == 5) SetWorldTransform(hdc, &turned);
    return hdc;
}

static void Scaled(void)
{
    /* Row 5 of the picture of Windows 10 */
    static const struct
    {
        int setup;
        int way;
        const char *row;
    } tests[] =
    {
        { 1, 5, "...........######################......." },
        { 1, 7, "...........##..................##......." },
        { 1, 10, "...........######################......." },
        { 1, 11, "###########......................######." },
        { 1, 14, "...........bbbbbbbbbbbbbbbbbbbbbb......." },
        { 1, 15, ".........##################rrrrrr......." },
        { 1, 19, ".........................##....rr......." },
        { 2, 5, ".................................######." },
        { 2, 7, ".................................#....#." },
        { 2, 10, ".................................######." },
        { 2, 11, "....................#############......#" },
        { 2, 14, ".................................bbbbbb." },
        { 3, 5, ".............###########................" },
        { 3, 10, ".............###########................" },
        { 3, 11, "..........###...........################" },
        { 3, 14, ".............bbbbbbbbbbb................" },
        { 3, 15, ".............rrr#########..............." },
        { 4, 5, "...........######################......." },
        { 4, 7, "...........##..................##......." },
        { 4, 10, "...........######################......." },
        { 4, 11, "###########......................######." },
        { 4, 14, "...........bbbbbbbbbbbbbbbbbbbbbb......." },
        { 4, 15, ".........##################rrrrrr......." },
        { 4, 19, ".........................##....rr......." },
        { 5, 5, ".............###########................" },
        { 5, 7, ".............#.........#................" },
        { 5, 10, ".............###########................" },
        { 5, 11, "..........###...........################" },
        { 5, 14, ".............bbbbbbbbbbb................" },
        { 5, 15, ".............rrr#########..............." },
        { 6, 5, "..........................###########..." },
        { 6, 7, "..........................#.........#..." },
        { 6, 10, "..........................###########..." },
        { 6, 11, "##########################...........###" },
        { 6, 14, "..........................bbbbbbbbbbb..." },
        { 6, 15, ".........................#########rrr..." },
        { 6, 19, "........................r..#............" },
    };
    /* Row 2 of a picture of four columns, and what ScrollDC tells */
    static const struct
    {
        int setup;
        const char *row;
        RECT update;
        RECT region;
    } more[] =
    {
        { 1, "..........................rbbb..........", { 20, 0, 0, 14 }, { -2, 0, 38, 14 } },
        { 2, "....................................rbbb", { 40, 0, 0, 14 }, { 19, 0, 39, 14 } },
        { 3, "...............rbbb.....................", { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
        { 4, "..........................rbbb..........", { 20, 0, 0, 14 }, { -2, 0, 38, 14 } },
        { 5, "...............rbbb.....................", { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
        { 6, ".................................rbbb...", { 40, 0, 0, 14 }, { -1, 0, 39, 14 } }
    };
    static const RECT all = { 0, 0, W, H };
    BITMAPINFO info;
    DWORD pixels[4] = { 0xff0000, 0x0000ff, 0x0000ff, 0x0000ff };
    char row[W + 1];
    unsigned int i;
    HRGN region;
    RECT update, box;
    HDC hdc, source;

    for (i = 0; i < _countof(tests); i++)
    {
        hdc = NewScaledDC(tests[i].setup);
        Draw(hdc, tests[i].way);
        Row(5, row);
        ok(strcmp(row, tests[i].row) == 0, "%s, setup %d: %s, expected %s\n", s_ways[tests[i].way], tests[i].setup, row,
           tests[i].row);
        DeleteDC(hdc);
    }

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = 4;
    info.bmiHeader.biHeight = -1;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    region = CreateRectRgn(0, 0, 1, 1);
    for (i = 0; i < _countof(more); i++)
    {
        hdc = NewScaledDC(more[i].setup);
        SetDIBitsToDevice(hdc, 3, 2, 4, 1, 0, 0, 0, 1, pixels, &info, DIB_RGB_COLORS);
        Row(2, row);
        ok(strcmp(row, more[i].row) == 0, "SetDIBitsToDevice, setup %d: %s, expected %s\n", more[i].setup, row, more[i].row);

        ok(ScrollDC(hdc, 4, 1, &all, &all, region, &update), "ScrollDC failed\n");
        GetRgnBox(region, &box);
        ok(EqualRect(&update, &more[i].update), "ScrollDC, setup %d: update %ld,%ld,%ld,%ld\n", more[i].setup, update.left,
           update.top, update.right, update.bottom);
        ok(EqualRect(&box, &more[i].region), "ScrollDC, setup %d: region %ld,%ld,%ld,%ld\n", more[i].setup, box.left,
           box.top, box.right, box.bottom);
        DeleteDC(hdc);
    }
    DeleteObject(region);

    /* Without the right-to-left layout the bit for the order of the columns does nothing */
    source = Source(LAYOUT_RTL);
    hdc = NewDC(LAYOUT_BITMAPORIENTATIONPRESERVED);
    BitBlt(hdc, 3, 2, 8, 8, source, 0, 0, SRCCOPY);
    CheckRow(__LINE__, hdc, 9, ".......bbbb.............................");
    DeleteSource(source);
}

/* A picture without any symmetry, or the same with its columns turned round */
static HDC NewPicture(BOOL reversed, DWORD *bits)
{
    HDC hdc = CreateCompatibleDC(NULL);
    void *pixels;
    int i, x;

    SelectObject(hdc, NewBitmap(12, 8, &pixels));
    for (i = 0; i < 12 * 8; i++)
    {
        x = i % 12;
        bits[i / 12 * 12 + (reversed ? 11 - x : x)] = RGB(i * 37 + 11, i * 101 + 5, 0x80 + i);
    }
    memcpy(pixels, bits, 12 * 8 * sizeof(DWORD));
    return hdc;
}

static const char *const s_clippedWays[] =
{
    "BitBlt", "MaskBlt", "StretchBlt, larger", "StretchBlt, smaller", "StretchBlt, upside down", "AlphaBlend",
    "AlphaBlend, larger", "AlphaBlend, smaller", "StretchDIBits", "StretchDIBits, larger, SRCINVERT",
};

/* left is where the picture starts in the DC, whichever way x runs */
static void DrawClipped(HDC hdc, int way, int left, int width, HDC source, const DWORD *bits, HBITMAP mask)
{
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 200, 0 };
    BITMAPINFO info;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = 12;
    info.bmiHeader.biHeight = -8;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetStretchBltMode(hdc, COLORONCOLOR);
    switch (way)
    {
        case 0: BitBlt(hdc, left, 2, width, 8, source, 0, 0, SRCCOPY); break;
        case 1: MaskBlt(hdc, left, 2, width, 8, source, 0, 0, mask, 0, 0, MAKEROP4(SRCCOPY, WHITENESS)); break;
        case 2: case 3: StretchBlt(hdc, left, 2, width, 11, source, 0, 0, 12, 8, SRCCOPY); break;
        case 4: StretchBlt(hdc, left, 12, width, -11, source, 0, 0, 12, 8, SRCCOPY); break;
        case 5: GdiAlphaBlend(hdc, left, 2, width, 8, source, 0, 0, 12, 8, blend); break;
        case 6: case 7: GdiAlphaBlend(hdc, left, 2, width, 11, source, 0, 0, 12, 8, blend); break;
        case 8: StretchDIBits(hdc, left, 2, width, 8, 0, 0, 12, 8, bits, &info, DIB_RGB_COLORS, SRCCOPY); break;
        case 9: StretchDIBits(hdc, left, 2, width, 11, 0, 0, 12, 8, bits, &info, DIB_RGB_COLORS, SRCINVERT); break;
    }
}

/* What a clip lets through of a copy to a mirrored DC: the same as of a copy of the picture with its columns turned round to
   the mirrored place in a plain DC */
static void Clipped(void)
{
    static const int widths[] = { 12, 12, 29, 7, 29, 12, 29, 7, 12, 29 };
    static const RECT clips[] = { { 0, 0, W, H }, { 6, 4, 9, 7 }, { 3, 2, 4, 14 }, { 14, 0, 15, 14 }, { 0, 9, W, 10 },
                                  { 5, 3, 31, 11 }, { 38, 0, 40, 2 }, { 7, 5, 7, 5 } };
    DWORD first[W * H], bits[2][12 * 8];
    BYTE maskBits[2][8 * 2];
    HBITMAP masks[2], picture;
    HDC sources[2], hdc;
    HRGN region;
    int i, j, x, way, clip;

    memset(maskBits, 0, sizeof(maskBits));
    for (i = 0; i < 12 * 8; i++)
    {
        x = i % 12;
        if ((i * 7 + x) % 5 < 3)
        {
            maskBits[0][i / 12 * 2 + x / 8] |= 0x80 >> (x % 8);
            x = 11 - x;
            maskBits[1][i / 12 * 2 + x / 8] |= 0x80 >> (x % 8);
        }
    }
    for (i = 0; i < 2; i++)
    {
        sources[i] = NewPicture(i, bits[i]);
        masks[i] = CreateBitmap(12, 8, 1, 1, maskBits[i]);
    }

    for (way = 0; way < (int)_countof(s_clippedWays); way++)
    {
        for (clip = 0; clip < (int)_countof(clips); clip++)
        {
            for (i = 0; i < 2; i++)
            {
                hdc = NewDC(i ? 0 : LAYOUT_RTL);
                region = i ? CreateRectRgn(W - clips[clip].right, clips[clip].top, W - clips[clip].left, clips[clip].bottom) :
                             CreateRectRgnIndirect(&clips[clip]);
                SelectClipRgn(hdc, region);
                DeleteObject(region);
                DrawClipped(hdc, way, i ? W - 3 - widths[way] : 3, widths[way], sources[i], bits[i], masks[i]);
                GdiFlush();
                if (!i)
                    memcpy(first, s_bits, sizeof(first));
                DeleteDC(hdc);
            }
            for (i = j = 0; i < W * H; i++)
                j += (first[i] ^ s_bits[i]) & 0xffffff ? 1 : 0;
            ok(j == 0, "%s, clip %d: %d pixels differ\n", s_clippedWays[way], clip, j);
        }
    }

    for (i = 0; i < 2; i++)
    {
        picture = GetCurrentObject(sources[i], OBJ_BITMAP);
        DeleteDC(sources[i]);
        DeleteObject(picture);
        DeleteObject(masks[i]);
    }
}

/* The layout has nothing to do with the origins of a DC that does not have it */
static void PlainOrigins(void)
{
    POINT point;
    HDC hdc = NewDC(0);

    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowOrgEx(hdc, 5, 3, NULL);
    ScaleViewportExtEx(hdc, 2, 1, 3, 1, NULL);
    GetWindowOrgEx(hdc, &point);
    ok(point.x == 5 && point.y == 3, "The origin is %ld,%ld\n", point.x, point.y);
    ScaleWindowExtEx(hdc, 2, 1, 3, 1, NULL);
    GetWindowOrgEx(hdc, &point);
    ok(point.x == 5 && point.y == 3, "The origin is %ld,%ld\n", point.x, point.y);

    /* Not measured on Windows */
    OffsetWindowOrgEx(hdc, 2, 1, NULL);
    ScaleViewportExtEx(hdc, 2, 1, 3, 1, NULL);
    GetWindowOrgEx(hdc, &point);
    if (is_reactos())
        ok(point.x == 7 && point.y == 4, "The origin is %ld,%ld\n", point.x, point.y);
    else
        trace("The origin is %ld,%ld\n", point.x, point.y);
    DeleteDC(hdc);
}

START_TEST(SetLayoutDrawing)
{
    s_canvas = NewBitmap(W, H, (void **)&s_bits);
    if (!s_canvas)
    {
        skip("No bitmap\n");
        return;
    }

    Coordinates();
    Pictures();
    Exceptions();
    Scaled();
    Clipped();
    PlainOrigins();
    DeleteObject(s_canvas);
}
