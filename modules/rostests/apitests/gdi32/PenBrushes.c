/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Geometric pens of one pixel, pens with a packed DIB and dashed pens draw with their brush
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) on a 32 bpp DIB section: a pen of one pixel has the pixels of the solid pen in the
 * colours PatBlt draws with the same brush, and the dashes of a hatched PS_DASH pen are three times as long as it is wide,
 * the gaps as long as it is wide.
 */

#include "precomp.h"

#define W 64
#define H 48
#define PAPER RGB(0xFF, 0xFF, 0xFF)

enum { HATCHED, MONO, DIB1, DIB4, BRUSHES };
enum { ACROSS, SLANTED, RECTANGLE, SHAPES };

static const char *g_brush[BRUSHES] = { "hatched", "monochrome bitmap", "DIB of 1 bpp", "DIB of 4 bpp" };
static const char *g_shape[SHAPES] = { "line across", "slanted line", "Rectangle" };
static HDC g_hdc;
static DWORD *g_bits;

/* The hatch, the bitmap or the packed DIB as a LOGBRUSH */
static void GetBrush(int brush, HBITMAP hbmMono, void *packed, LOGBRUSH *plb)
{
    BITMAPINFO *bmi = packed;
    DWORD *bits;
    int i, bpp = brush == DIB1 ? 1 : 4;

    plb->lbStyle = brush == HATCHED ? BS_HATCHED : brush == MONO ? BS_PATTERN : BS_DIBPATTERNPT;
    plb->lbColor = brush == HATCHED ? RGB(0xC0, 0x40, 0) : DIB_RGB_COLORS;
    plb->lbHatch = brush == HATCHED ? HS_CROSS : brush == MONO ? (ULONG_PTR)hbmMono : (ULONG_PTR)packed;
    if (brush < DIB1)
        return;

    ZeroMemory(packed, sizeof(BITMAPINFOHEADER) + 16 * sizeof(RGBQUAD) + 8 * sizeof(DWORD));
    bmi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi->bmiHeader.biWidth = bmi->bmiHeader.biHeight = 8;
    bmi->bmiHeader.biPlanes = 1;
    bmi->bmiHeader.biBitCount = bpp;
    bmi->bmiColors[0].rgbRed = 0xC0;
    bmi->bmiColors[0].rgbGreen = 0x80;
    bmi->bmiColors[0].rgbBlue = 0x40;
    bmi->bmiColors[1].rgbRed = 0x20;
    bmi->bmiColors[1].rgbGreen = 0x40;
    bmi->bmiColors[1].rgbBlue = 0x60;
    bits = (DWORD *)&bmi->bmiColors[1 << bpp];
    for (i = 0; i < 8; i++)
        bits[i] = bpp == 1 ? (i & 1 ? 0xF0 : 0x3C) : (i & 1 ? 0x00001111 : 0x11110000);
}

static void Draw(int shape, HPEN hpen, DWORD *pixels)
{
    HGDIOBJ hpenOld, hbrOld;

    PatBlt(g_hdc, 0, 0, W, H, WHITENESS);
    hpenOld = SelectObject(g_hdc, hpen);
    hbrOld = SelectObject(g_hdc, GetStockObject(NULL_BRUSH));
    if (shape == RECTANGLE)
    {
        ok(Rectangle(g_hdc, 9, 9, 50, 38), "Rectangle failed\n");
    }
    else
    {
        MoveToEx(g_hdc, shape == ACROSS ? 8 : 9, shape == ACROSS ? 20 : 9, NULL);
        ok(LineTo(g_hdc, shape == ACROSS ? 55 : 50, shape == ACROSS ? 20 : 38), "LineTo failed\n");
    }
    SelectObject(g_hdc, hbrOld);
    SelectObject(g_hdc, hpenOld);
    GdiFlush();
    memcpy(pixels, g_bits, W * H * sizeof(DWORD));
}

#define LINES_CX 64
#define LINES_CY 24

static const DWORD g_styles[] = { PS_SOLID, PS_DASH, PS_DOT, PS_DASHDOT, PS_DASHDOTDOT };

/* Eight lines, and the rectangle 6,3-49,22 */
static const POINT g_lines[8][2] =
{
    { { 6, 10 }, { 50, 10 } }, { { 50, 10 }, { 6, 10 } }, { { 20, 3 }, { 20, 23 } }, { { 20, 23 }, { 20, 3 } },
    { { 6, 3 }, { 47, 21 } }, { { 47, 21 }, { 6, 3 } }, { { 6, 21 }, { 33, 3 } }, { { 8, 2 }, { 20, 22 } },
};

/* The FNV-1a hash of the 64 x 24 pixels after each of them, for a pen of one pixel with a black HS_CROSS hatch: by style, for
   flat and round ends, in the background modes OPAQUE (background 0x202020) and TRANSPARENT */
static const DWORD g_hashes[_countof(g_styles)][2][2][_countof(g_lines) + 1] =
{
    {   /* PS_SOLID */
        { { 0x9fddc691, 0x9fddc691, 0x61812ec5, 0x61812ec5, 0x4883a1f6,
            0x4883a1f6, 0xfb5c45d4, 0x160a3421, 0x03c71399 },
          { 0x3fd80822, 0x3fd80822, 0x61812ec5, 0x61812ec5, 0xd40cdf14,
            0xd40cdf14, 0xc2730a2a, 0x84026b3e, 0x5fee4f47 } },
        { { 0xd97a68ca, 0xd97a68ca, 0x4afa9a72, 0x4afa9a72, 0xf367bef7,
            0xf367bef7, 0xef17c0c5, 0xa51d1b96, 0x03c71399 },
          { 0x3fd80822, 0x3fd80822, 0x4afa9a72, 0x4afa9a72, 0xd40cdf14,
            0xd40cdf14, 0xaaf76edb, 0x0f24e479, 0x5fee4f47 } }
    },
    {   /* PS_DASH */
        { { 0xaa0a6018, 0x319f692a, 0x2a5020f2, 0x9cfb9a72, 0x8f3b7f56,
            0x15f7b3cc, 0x85b9419e, 0x69fe984e, 0x23ba1b35 },
          { 0x3fd80822, 0x3fd80822, 0x2a5020f2, 0x9cfb9a72, 0x3e7b7473,
            0x86455a00, 0x00a55f28, 0x1e5137fe, 0x2bfd2540 } },
        { { 0xaa0a6018, 0xf1b9c244, 0x2a5020f2, 0x425193f2, 0xd31ac163,
            0xe2e4df80, 0x75433606, 0xc808c843, 0x18ab5d75 },
          { 0x3fd80822, 0x3fd80822, 0x2a5020f2, 0x425193f2, 0x5659ddeb,
            0x18fb0d32, 0x277bc61a, 0x2dd96878, 0xb89d17b7 } }
    },
    {   /* PS_DOT */
        { { 0x0043cdf9, 0x3e9933a9, 0x942caec5, 0xcb55aec5, 0xf8ffec09,
            0x2c3be1c5, 0x3f422ebb, 0x74802283, 0xd3f8af53 },
          { 0x3fd80822, 0x504e6fc5, 0x942caec5, 0xcb55aec5, 0x254ebdd5,
            0x56047107, 0x00a55f28, 0xdf6c967f, 0x163e8a80 } },
        { { 0x0043cdf9, 0xd014cb59, 0x942caec5, 0x6b7eaec5, 0x77626517,
            0xe0e8d1a0, 0xd91424da, 0x16e51621, 0x63cd2e2d },
          { 0x3fd80822, 0x3fd80822, 0x942caec5, 0x6b7eaec5, 0xf226078f,
            0x7cc667f0, 0x717be5ec, 0x18f4c6f9, 0x88bea6f6 } }
    },
    {   /* PS_DASHDOT */
        { { 0xe1874859, 0xd4b63a89, 0xcd81aec5, 0x2700aec5, 0x86470969,
            0xe6fd9a55, 0x0ec8f96d, 0x65731706, 0x2a8dc0cd },
          { 0x3fd80822, 0x6eda0455, 0xcd81aec5, 0x2700aec5, 0xfbaf7733,
            0x02652a65, 0x3fa7eedf, 0x84026b3e, 0x32d3cea0 } },
        { { 0x17356d42, 0x17356d42, 0x6efa1a72, 0x6efa1a72, 0x4f74e909,
            0x44b2fc79, 0xa3d63934, 0xd00b87d5, 0xfd0d7831 },
          { 0x3fd80822, 0x3fd80822, 0x6efa1a72, 0x6efa1a72, 0x02652a65,
            0x9527214e, 0x42d1681b, 0x7d061e77, 0xf9a14bcf } }
    },
    {   /* PS_DASHDOTDOT */
        { { 0x57d41279, 0x5588cf69, 0x305020f2, 0xe8fb9a72, 0x2d2d93ed,
            0xbef5fa81, 0xfc5d6da4, 0x72e94a4a, 0x4c81af09 },
          { 0x3fd80822, 0x504e6fc5, 0x305020f2, 0xe8fb9a72, 0x3e7b7473,
            0xa2040764, 0x00a55f28, 0x1e5137fe, 0x4f5c7217 } },
        { { 0x57d41279, 0x956c92d9, 0x305020f2, 0xba5193f2, 0x1a2f1762,
            0xdfef4023, 0x54847eaa, 0x38c3b47c, 0xba13274c },
          { 0x3fd80822, 0x3fd80822, 0x305020f2, 0xba5193f2, 0x1e9e43c2,
            0x3e10d87b, 0x277bc61a, 0x2dd96878, 0x41427b76 } }
    }
};

static void TestThinLines(void)
{
    LOGBRUSH lb = { BS_HATCHED, RGB(0, 0, 0), HS_CROSS };
    HGDIOBJ hbrOld = GetCurrentObject(g_hdc, OBJ_BRUSH);
    COLORREF crOld = SetBkColor(g_hdc, RGB(0x20, 0x20, 0x20));
    int style, round, mode, line, x, y;

    for (style = 0; style < (int)_countof(g_styles); style++)
    {
        for (round = 0; round < 2; round++)
        {
            HPEN hpen = ExtCreatePen(PS_GEOMETRIC | (round ? PS_ENDCAP_ROUND : PS_ENDCAP_FLAT) | g_styles[style], 1, &lb, 0, NULL);
            HGDIOBJ hpenOld = SelectObject(g_hdc, hpen);

            ok(hpen != NULL, "style %lu: no pen\n", g_styles[style]);
            for (mode = 0; mode < 2; mode++)
            {
                SetBkMode(g_hdc, mode ? TRANSPARENT : OPAQUE);
                for (line = 0; line <= (int)_countof(g_lines); line++)
                {
                    DWORD hash = 2166136261u;

                    /* The paper is made white with a brush in the DC, the shapes are drawn without one */
                    SelectObject(g_hdc, hbrOld);
                    PatBlt(g_hdc, 0, 0, W, H, WHITENESS);
                    SelectObject(g_hdc, GetStockObject(NULL_BRUSH));
                    if (line < (int)_countof(g_lines))
                    {
                        MoveToEx(g_hdc, g_lines[line][0].x, g_lines[line][0].y, NULL);
                        ok(LineTo(g_hdc, g_lines[line][1].x, g_lines[line][1].y), "LineTo failed\n");
                    }
                    else
                    {
                        ok(Rectangle(g_hdc, 6, 3, 49, 22), "Rectangle failed\n");
                    }
                    GdiFlush();
                    for (y = 0; y < LINES_CY; y++)
                    {
                        for (x = 0; x < LINES_CX; x++)
                            hash = (hash ^ (g_bits[y * W + x] & 0xFFFFFF)) * 16777619u;
                    }
                    ok(hash == g_hashes[style][round][mode][line],
                       "style %lu, %s ends, %s, line %d: other pixels, hash 0x%08lx, expected 0x%08lx\n", g_styles[style],
                       round ? "round" : "flat", mode ? "transparent" : "opaque", line, hash, g_hashes[style][round][mode][line]);
                }
            }
            SelectObject(g_hdc, hpenOld);
            DeleteObject(hpen);
        }
    }

    SetBkColor(g_hdc, crOld);
    SelectObject(g_hdc, hbrOld);
}

#define PIXELS_CX 64
#define PIXELS_CY 40

enum { POLYLINE, POLYLINETO, POLYGON, POLYPOLYLINE, POLYPOLYGON, STROKELINES, STROKECLOSED, CALLS };

static const char *g_call[CALLS] =
    { "Polyline", "PolylineTo", "Polygon", "PolyPolyline", "PolyPolygon", "StrokePath of lines", "StrokePath of a closed figure" };

/* The FNV-1a hash of the 64 x 40 colours after each call but the last two, which draw what Polyline and Polygon draw, for a pen
   of one pixel with the hatch HS_CROSS: by style, for flat and round ends. 0 is a shape that is not compared. */
static const DWORD g_shapeHashes[_countof(g_styles)][2][STROKELINES] =
{
    { { 0xb86af641, 0xae116e08, 0xa80f3f56, 0xa47f484f, 0x92f3f77c },
      { 0x8e30f641, 0xb8926e08, 0xa80f3f56, 0xe87c484f, 0x92f3f77c } },
    { { 0x8fd93091, 0x8a4c85b8, 0x2d8cf210, 0x88a14440, 0xd3474d98 },
      { 0x1fb9c870, 0,          0x70dfc9c9, 0x493785f4, 0x258e2ff2 } },
    { { 0xb1d77aa6, 0x52607fe0, 0,          0x90e68aaa, 0xc7f8c2e7 },
      { 0xe975ace6, 0,          0x0e98ae28, 0x5d1be048, 0xa006e048 } },
    { { 0xa5c2f055, 0x8721f764, 0,          0x482fa900, 0xc229c6c4 },
      { 0x8a1a5953, 0,          0x814ebd51, 0x68e6bf4c, 0xea6a5ed1 } },
    { { 0xd386863c, 0xed7e85b8, 0x318d2397, 0xd810442d, 0x73fd6271 },
      { 0x8a954501, 0,          0x6a9f1d51, 0x8ab97d8f, 0xa907fbbe } }
};

static void TestThinShapes(void)
{
    static const POINT lines[5] = { { 6, 30 }, { 20, 6 }, { 34, 30 }, { 48, 9 }, { 56, 9 } };
    static const POINT triangle[3] = { { 8, 33 }, { 30, 5 }, { 55, 27 } };
    static const POINT two[6] = { { 5, 5 }, { 29, 5 }, { 29, 17 }, { 35, 34 }, { 56, 22 }, { 40, 12 } };
    static const DWORD countLines[2] = { 3, 3 };
    static const INT countPolygons[2] = { 3, 3 };
    LOGBRUSH lb = { BS_HATCHED, RGB(0xC0, 0x40, 0), HS_CROSS };
    HGDIOBJ hbrOld = GetCurrentObject(g_hdc, OBJ_BRUSH);
    COLORREF crOld = SetBkColor(g_hdc, RGB(0xFF, 0xFF, 0));
    int style, round, call, x, y;
    BOOL ret = FALSE;

    SetBkMode(g_hdc, OPAQUE);
    for (style = 0; style < (int)_countof(g_styles); style++)
    {
        for (round = 0; round < 2; round++)
        {
            HPEN hpen = ExtCreatePen(PS_GEOMETRIC | (round ? PS_ENDCAP_ROUND : PS_ENDCAP_FLAT) | g_styles[style], 1, &lb, 0, NULL);
            HGDIOBJ hpenOld = SelectObject(g_hdc, hpen);

            ok(hpen != NULL, "style %lu: no pen\n", g_styles[style]);
            for (call = 0; call < CALLS; call++)
            {
                DWORD want = g_shapeHashes[style][round][call == STROKELINES ? POLYLINE : call == STROKECLOSED ? POLYGON : call];
                DWORD hash = 2166136261u;

                if (!want)
                    continue;

                SelectObject(g_hdc, hbrOld);
                PatBlt(g_hdc, 0, 0, W, H, WHITENESS);
                SelectObject(g_hdc, GetStockObject(NULL_BRUSH));
                switch (call)
                {
                    case POLYLINE:
                        ret = Polyline(g_hdc, lines, 5);
                        break;
                    case POLYLINETO:
                        MoveToEx(g_hdc, 6, 8, NULL);
                        LineTo(g_hdc, 11, 8);
                        ret = PolylineTo(g_hdc, lines + 1, 4);
                        break;
                    case POLYGON:
                        ret = Polygon(g_hdc, triangle, 3);
                        break;
                    case POLYPOLYLINE:
                        ret = PolyPolyline(g_hdc, two, countLines, 2);
                        break;
                    case POLYPOLYGON:
                        ret = PolyPolygon(g_hdc, two, countPolygons, 2);
                        break;
                    case STROKELINES:
                    case STROKECLOSED:
                        BeginPath(g_hdc);
                        if (call == STROKELINES)
                            Polyline(g_hdc, lines, 5);
                        else
                            Polygon(g_hdc, triangle, 3);
                        EndPath(g_hdc);
                        ret = StrokePath(g_hdc);
                        break;
                }
                ok(ret, "%s failed\n", g_call[call]);

                for (y = 0; y < PIXELS_CY; y++)
                {
                    for (x = 0; x < PIXELS_CX; x++)
                        hash = (hash ^ GetPixel(g_hdc, x, y)) * 16777619u;
                }
                ok(hash == want, "style %lu, %s ends, %s: other pixels, hash 0x%08lx, expected 0x%08lx\n", g_styles[style],
                   round ? "round" : "flat", g_call[call], hash, want);
            }
            SelectObject(g_hdc, hpenOld);
            DeleteObject(hpen);
        }
    }

    SetBkColor(g_hdc, crOld);
    SelectObject(g_hdc, hbrOld);
}

#define TALL_CX 220
#define TALL_CY 3000
#define TALL_LINES 101

/* A path of more than 300000 runs of pixels has the pixels its lines have one by one. Not compared with Windows */
static void TestManyRuns(void)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), TALL_CX, -TALL_CY, 1, 32, BI_RGB } };
    LOGBRUSH lb = { BS_HATCHED, RGB(0xC0, 0x40, 0), HS_CROSS };
    static POINT zigzag[TALL_LINES + 1];
    DWORD *bits[2] = { NULL, NULL };
    int i, pass, drawn = 0, wrong = 0;
    HGDIOBJ hpenOld, hbmOld;
    HBITMAP hbm[2];
    HPEN hpen;
    HDC hdc;

    for (i = 0; i <= TALL_LINES; i++)
    {
        zigzag[i].x = 5 + 2 * i;
        zigzag[i].y = (i & 1) ? TALL_CY - 1 : 0;
    }

    hdc = CreateCompatibleDC(NULL);
    hpen = ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_ROUND, 1, &lb, 0, NULL);
    ok(hpen != NULL, "No pen\n");
    hpenOld = SelectObject(hdc, hpen);
    SetBkColor(hdc, RGB(0xFF, 0xFF, 0));
    for (pass = 0; pass < 2; pass++)
    {
        hbm[pass] = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits[pass], NULL, 0);
        ok(hbm[pass] != NULL, "No bitmap\n");
        if (!hbm[pass])
            break;

        hbmOld = SelectObject(hdc, hbm[pass]);
        PatBlt(hdc, 0, 0, TALL_CX, TALL_CY, WHITENESS);
        if (pass == 0)
        {
            ok(Polyline(hdc, zigzag, TALL_LINES + 1), "Polyline failed\n");
        }
        else
        {
            MoveToEx(hdc, zigzag[0].x, zigzag[0].y, NULL);
            for (i = 1; i <= TALL_LINES; i++)
                LineTo(hdc, zigzag[i].x, zigzag[i].y);
        }
        GdiFlush();
        SelectObject(hdc, hbmOld);
    }

    if (bits[0] && bits[1])
    {
        for (i = 0; i < TALL_CX * TALL_CY; i++)
        {
            drawn += (bits[0][i] & 0xFFFFFF) != 0xFFFFFF;
            wrong += (bits[0][i] ^ bits[1][i]) != 0;
        }
        ok(drawn > 200000, "A path of many runs: %d pixels\n", drawn);
        ok(wrong == 0, "A path of many runs: %d pixels are not those of its lines\n", wrong);
    }
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    if (hbm[0])
        DeleteObject(hbm[0]);
    if (bits[1])
        DeleteObject(hbm[1]);
    DeleteDC(hdc);
}

START_TEST(PenBrushes)
{
    static const WORD mono[8] = { 0x0F, 0x1E, 0x3C, 0x78, 0xF0, 0xE1, 0xC3, 0x87 };
    static const int widths[] = { 1, 2, 5, 8 };
    static DWORD brushed[W * H], gaps[W * H], outline[W * H], got[W * H];
    static DWORD packed[(sizeof(BITMAPINFOHEADER) + 16 * sizeof(RGBQUAD)) / sizeof(DWORD) + 8];
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    LOGBRUSH solid = { BS_SOLID, RGB(0, 0, 0), 0 };
    HBITMAP hbm, hbmOld, hbmMono = CreateBitmap(8, 8, 1, 1, mono);
    int brush, mode, shape, w, i;

    g_hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(g_hdc, &bmi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    ok(hbm != NULL && hbmMono != NULL, "No bitmap\n");
    if (!hbm)
        return;
    hbmOld = SelectObject(g_hdc, hbm);
    SetTextColor(g_hdc, RGB(0, 0xFF, 0));
    SetBkColor(g_hdc, RGB(0, 0xFF, 0xFF));

    TestThinLines();
    TestThinShapes();
    TestManyRuns();

    for (brush = 0; brush < BRUSHES; brush++)
    {
        for (mode = TRANSPARENT; mode <= OPAQUE; mode++)
        {
            LOGBRUSH lb;
            HBRUSH hbr, hbrOld;

            GetBrush(brush, hbmMono, packed, &lb);
            hbr = brush < DIB1 ? CreateBrushIndirect(&lb) : CreateDIBPatternBrushPt(packed, DIB_RGB_COLORS);
            ok(hbr != NULL, "%s: no brush\n", g_brush[brush]);

            /* What the brush draws, and for the hatch what it leaves alone */
            hbrOld = SelectObject(g_hdc, hbr);
            SetBkMode(g_hdc, OPAQUE);
            PatBlt(g_hdc, 0, 0, W, H, PATCOPY);
            GdiFlush();
            memcpy(brushed, g_bits, sizeof(brushed));
            for (i = 0; i < W * H; i++)
                gaps[i] = brush == HATCHED && mode == TRANSPARENT && (brushed[i] & 0xFFFFFF) == 0x00FFFF;
            SelectObject(g_hdc, hbrOld);
            SetBkMode(g_hdc, mode);

            for (w = 0; w < (int)_countof(widths); w++)
            {
                HPEN hpen = ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_FLAT, widths[w], &lb, 0, NULL);
                HPEN hpenSolid = ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_FLAT, widths[w], &solid, 0, NULL);

                ok(hpen != NULL, "%s, width %d: no pen\n", g_brush[brush], widths[w]);
                for (shape = 0; shape < SHAPES; shape++)
                {
                    int in = 0, bad = 0, out = 0;

                    Draw(shape, hpenSolid, outline);
                    Draw(shape, hpen, got);
                    for (i = 0; i < W * H; i++)
                    {
                        BOOL bLine = (outline[i] & 0xFFFFFF) == 0;
                        DWORD want = bLine && !gaps[i] ? brushed[i] & 0xFFFFFF : 0xFFFFFF;

                        in += bLine;
                        if ((got[i] & 0xFFFFFF) == want)
                            continue;
                        if (bLine)
                            bad++;
                        else
                            out++;
                    }
                    ok(in >= 41, "%s, width %d: the solid pen drew %d pixels\n", g_shape[shape], widths[w], in);
                    ok(bad == 0 && out == 0, "%s, %s, width %d, %s: %d of %d pixels are not those of the brush, %d beside\n",
                       g_brush[brush], mode == OPAQUE ? "opaque" : "transparent", widths[w], g_shape[shape], bad, in, out);
                }
                DeleteObject(hpen);

                /* The dashes start at the start of the line */
                if (brush == HATCHED)
                {
                    int bad = 0, drawn = 0;

                    hpen = ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_FLAT | PS_DASH, widths[w], &lb, 0, NULL);
                    Draw(ACROSS, hpenSolid, outline);
                    Draw(ACROSS, hpen, got);
                    for (i = 0; i < W * H; i++)
                    {
                        BOOL bLine = (outline[i] & 0xFFFFFF) == 0 && (i % W - 8) % (4 * widths[w]) < 3 * widths[w];

                        drawn += bLine;
                        bad += (got[i] & 0xFFFFFF) != (bLine && !gaps[i] ? brushed[i] & 0xFFFFFF : 0xFFFFFF);
                    }
                    ok(drawn >= 36 && bad == 0, "dashed, %s, width %d: %d wrong pixels, %d in the dashes\n",
                       mode == OPAQUE ? "opaque" : "transparent", widths[w], bad, drawn);
                    DeleteObject(hpen);
                }
                DeleteObject(hpenSolid);
            }
            DeleteObject(hbr);
        }
    }

    SelectObject(g_hdc, hbmOld);
    DeleteObject(hbm);
    DeleteObject(hbmMono);
    DeleteDC(g_hdc);
}
