/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A wide geometric pen fills its line with the hatched or monochrome pattern brush it was made with
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) with a pen of 5: the line has the pixels PatBlt draws with the same brush. The
 * gaps of the hatch are left alone in the transparent background mode, the pattern has both its colours in either mode.
 */

#include "precomp.h"

#define W 48
#define H 40
#define LINE RGB(0xC6, 0x29, 0x10)
#define GAP RGB(0x21, 0x94, 0xE7)
#define INK RGB(0x08, 0x52, 0x31)
#define PAPER RGB(0xFF, 0xFF, 0xFF)

static const char *g_draw[] = { "LineTo", "Ellipse" };
static HDC g_hdc;

static void Read(COLORREF *pixels)
{
    int i;

    for (i = 0; i < W * H; i++)
        pixels[i] = GetPixel(g_hdc, i % W, i / W);
}

static void Draw(int draw, HPEN hpen, COLORREF *pixels)
{
    HGDIOBJ hpenOld, hbrOld;

    /* Before the brush is taken away: PatBlt may draw nothing without one */
    PatBlt(g_hdc, 0, 0, W, H, WHITENESS);
    hpenOld = SelectObject(g_hdc, hpen);
    hbrOld = SelectObject(g_hdc, GetStockObject(NULL_BRUSH));
    if (draw)
    {
        ok(Ellipse(g_hdc, 6, 5, 41, 34), "Ellipse failed\n");
    }
    else
    {
        MoveToEx(g_hdc, 8, 8, NULL);
        ok(LineTo(g_hdc, 38, 30), "LineTo failed\n");
    }
    SelectObject(g_hdc, hbrOld);
    SelectObject(g_hdc, hpenOld);
    Read(pixels);
}

START_TEST(WidePenBrush)
{
    static const WORD pattern[8] = { 0x0F, 0x1E, 0x3C, 0x78, 0xF0, 0xE1, 0xC3, 0x87 };
    static const WORD depths[] = { 32, 24, 16 };
    static COLORREF brushed[W * H], outline[W * H], got[W * H];
    int d, brush, mode, draw, i;

    for (d = 0; d < (int)_countof(depths); d++)
    {
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, depths[d], BI_RGB } };
        LOGBRUSH solid = { BS_SOLID, INK, 0 };
        HBITMAP hbm, hbmOld, hbmPattern;
        HPEN hpenSolid;
        void *bits;

        g_hdc = CreateCompatibleDC(NULL);
        hbm = CreateDIBSection(g_hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (!hbm)
        {
            skip("No DIB section of %u bpp\n", depths[d]);
            DeleteDC(g_hdc);
            continue;
        }
        hbmOld = SelectObject(g_hdc, hbm);
        hbmPattern = CreateBitmap(8, 8, 1, 1, pattern);
        hpenSolid = ExtCreatePen(PS_GEOMETRIC | PS_SOLID, 5, &solid, 0, NULL);
        SetBkColor(g_hdc, GAP);
        SetTextColor(g_hdc, INK);

        for (brush = 0; brush < 2; brush++)
        {
            LOGBRUSH lb = { brush ? BS_PATTERN : BS_HATCHED, brush ? 0 : LINE, brush ? (ULONG_PTR)hbmPattern : HS_CROSS };
            HPEN hpen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID, 5, &lb, 0, NULL);
            HBRUSH hbr = CreateBrushIndirect(&lb), hbrOld;
            const char *name = brush ? "monochrome pattern" : "hatched";
            COLORREF line;

            ok(hpen != NULL, "%u bpp %s: no pen\n", depths[d], name);
            SetBkMode(g_hdc, OPAQUE);
            hbrOld = SelectObject(g_hdc, hbr);
            ok(PatBlt(g_hdc, 0, 0, W, H, PATCOPY), "PatBlt failed\n");
            Read(brushed);
            SelectObject(g_hdc, hbrOld);
            line = brushed[4]; /* on the vertical line of the hatch */
            ok(brushed[0] != line, "%u bpp %s: PatBlt drew one colour 0x%lx\n", depths[d], name, line);

            for (draw = 0; draw < (int)_countof(g_draw); draw++)
            {
                Draw(draw, hpenSolid, outline);
                for (mode = TRANSPARENT; mode <= OPAQUE; mode++)
                {
                    const char *bk = mode == OPAQUE ? "opaque" : "transparent";
                    int in = 0, bad = 0, out = 0;

                    SetBkMode(g_hdc, mode);
                    Draw(draw, hpen, got);
                    for (i = 0; i < W * H; i++)
                    {
                        if (outline[i] == PAPER)
                        {
                            out += got[i] != PAPER;
                            continue;
                        }
                        in++;
                        if (mode == TRANSPARENT && !brush && brushed[i] != line)
                            bad += got[i] != PAPER;
                        else
                            bad += got[i] != brushed[i];
                    }
                    ok(in > 100, "%u bpp %s: the solid pen drew %d pixels\n", depths[d], g_draw[draw], in);
                    ok(bad == 0, "%u bpp %s %s %s: %d of %d pixels of the line are not those of the brush\n", depths[d], name,
                       bk, g_draw[draw], bad, in);
                    ok(out == 0, "%u bpp %s %s %s: %d pixels beside the line\n", depths[d], name, bk, g_draw[draw], out);
                }
            }
            DeleteObject(hbr);
            DeleteObject(hpen);
        }
        DeleteObject(hpenSolid);
        DeleteObject(hbmPattern);
        SelectObject(g_hdc, hbmOld);
        DeleteObject(hbm);
        DeleteDC(g_hdc);
    }
}
