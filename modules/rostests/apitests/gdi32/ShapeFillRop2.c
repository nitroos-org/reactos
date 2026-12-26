/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The interior of Polygon, Rectangle, Ellipse and the other filled shapes is combined with the pixels by
 *              the raster operation of the DC (SetROP2)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * SetROP2 is documented for pens and for the interiors of filled objects, with the meaning of each of its 16 codes.
 * The shapes are drawn without a pen. The pixels a shape covers are those that R2_COPYPEN changes; under every other
 * operation each of them must hold the documented result and every other pixel must be unchanged. Drawn a second time,
 * R2_NOT, R2_XORPEN and R2_NOTXORPEN give back what was there: programs draw a caret or a drag frame like that and
 * take it away again (a word processor's caret: polygons one pixel wide with a black brush and R2_NOTXORPEN).
 *
 * Measured on Windows: Rectangle has no gaps under R2_BLACK, R2_NOT and R2_WHITE, which do not depend on the brush, while
 * the other shapes keep the gaps of a transparent hatch there. With a pen one pixel wide the interior of Rectangle ends
 * before the outline, so that the operation combines each pixel once. With a wide or a geometric pen the gaps stay under
 * those three operations too.
 */

#include "precomp.h"

#define W 48
#define H 40
#define BRUSH RGB(0x5A, 0x3C, 0x96)
#define BRUSHPIX 0x5A3C96
#define GAP RGB(0x11, 0xD2, 0x74)
#define GAPPIX 0x11D274
#define PEN RGB(0xC3, 0x69, 0x0F)
#define PENPIX 0xC3690F

enum { S_CARET, S_TRIANGLE, S_POLYPOLYGON, S_RECTANGLE, S_ELLIPSE, S_ROUNDRECT, S_PIE, S_CHORD, S_FILLPATH, S_PAINTRGN, S_COUNT };
static const char *g_shape[S_COUNT] = { "one pixel wide polygon", "triangle", "PolyPolygon", "Rectangle", "Ellipse", "RoundRect", "Pie", "Chord", "FillPath", "PaintRgn" };
enum { B_SOLID, B_HATCH_OPAQUE, B_HATCH_TRANSPARENT, B_COUNT };
static const char *g_brush[B_COUNT] = { "solid", "hatched opaque", "hatched transparent" };

static DWORD *g_px;
static DWORD g_bg[W * H], g_copy[W * H];

/* Bit 3 of the code minus one is the result for pen 1 and destination 1, bit 2 for 1 and 0, bit 1 for 0 and 1, bit 0 for 0 and 0 */
static DWORD Combine(int rop, DWORD dst, DWORD pen)
{
    DWORD m = rop - 1, r = 0;

    if (m & 1) r |= ~pen & ~dst;
    if (m & 2) r |= ~pen & dst;
    if (m & 4) r |= pen & ~dst;
    if (m & 8) r |= pen & dst;
    return r & 0xFFFFFF;
}

static BOOL Draw(HDC hdc, int shape)
{
    static const POINT caret[4] = { { 20, 30 }, { 21, 30 }, { 21, 8 }, { 20, 8 } };
    static const POINT triangle[3] = { { 5, 34 }, { 24, 5 }, { 43, 30 } };
    static const POINT two[8] = { { 2, 4 }, { 20, 4 }, { 20, 25 }, { 2, 25 }, { 25, 12 }, { 42, 12 }, { 42, 35 }, { 25, 35 } };
    static const INT counts[2] = { 4, 4 };
    HRGN hrgn;
    BOOL ret = FALSE;

    switch (shape)
    {
        case S_CARET: ret = Polygon(hdc, caret, 4); break;
        case S_TRIANGLE: ret = Polygon(hdc, triangle, 3); break;
        case S_POLYPOLYGON: ret = PolyPolygon(hdc, two, counts, 2); break;
        case S_RECTANGLE: ret = Rectangle(hdc, 6, 5, 40, 33); break;
        case S_ELLIPSE: ret = Ellipse(hdc, 6, 5, 40, 33); break;
        case S_ROUNDRECT: ret = RoundRect(hdc, 6, 5, 40, 33, 12, 10); break;
        case S_PIE: ret = Pie(hdc, 6, 5, 40, 33, 40, 5, 6, 8); break;
        case S_CHORD: ret = Chord(hdc, 6, 5, 40, 33, 6, 8, 40, 30); break;
        case S_FILLPATH: ret = BeginPath(hdc) && Polygon(hdc, triangle, 3) && EndPath(hdc) && FillPath(hdc); break;
        case S_PAINTRGN:
            hrgn = CreateEllipticRgn(6, 5, 40, 33);
            ret = PaintRgn(hdc, hrgn);
            DeleteObject(hrgn);
            break;
    }
    GdiFlush();
    return ret;
}

static void Test(HDC hdc, int shape, int brush)
{
    int rop, i, covered = 0;

    SetBkMode(hdc, brush == B_HATCH_TRANSPARENT ? TRANSPARENT : OPAQUE);
    SetROP2(hdc, R2_COPYPEN);
    memcpy(g_px, g_bg, sizeof(g_bg));
    ok(Draw(hdc, shape), "%s, %s: failed\n", g_shape[shape], g_brush[brush]);
    for (i = 0; i < W * H; i++)
    {
        g_copy[i] = g_px[i] & 0xFFFFFF;
        covered += g_copy[i] != g_bg[i];
    }
    ok(covered >= (brush == B_SOLID ? 22 : 1), "%s, %s: only %d pixels drawn\n", g_shape[shape], g_brush[brush], covered);

    for (rop = R2_BLACK; rop <= R2_WHITE; rop++)
    {
        int bad = 0, outside = 0, left = 0;

        SetROP2(hdc, rop);
        memcpy(g_px, g_bg, sizeof(g_bg));
        ok(Draw(hdc, shape), "%s, %s, operation %d: failed\n", g_shape[shape], g_brush[brush], rop);
        for (i = 0; i < W * H; i++)
        {
            DWORD now = g_px[i] & 0xFFFFFF;
            int x = i % W, y = i / W;

            if (shape == S_RECTANGLE && (rop == R2_BLACK || rop == R2_NOT || rop == R2_WHITE) && x >= 6 && x < 39 && y >= 5 && y < 32)
                bad += now != Combine(rop, g_bg[i], BRUSHPIX);
            else if (g_copy[i] == g_bg[i])
                outside += now != g_bg[i];
            else
                bad += now != Combine(rop, g_bg[i], g_copy[i]);
        }
        ok(bad == 0, "%s, %s, operation %d: %d of %d pixels wrong\n", g_shape[shape], g_brush[brush], rop, bad, covered);
        ok(outside == 0, "%s, %s, operation %d: %d other pixels changed\n", g_shape[shape], g_brush[brush], rop, outside);

        if (rop == R2_NOT || rop == R2_XORPEN || rop == R2_NOTXORPEN || rop == R2_NOP)
        {
            Draw(hdc, shape);
            for (i = 0; i < W * H; i++)
                left += (g_px[i] & 0xFFFFFF) != g_bg[i];
            ok(left == 0, "%s, %s, operation %d: %d pixels left after the second time\n", g_shape[shape], g_brush[brush], rop, left);
        }
    }
}

/* Rectangle with a pen of one pixel and a solid brush: the outline and the interior do not overlap */
static void TestOutline(HDC hdc)
{
    HPEN hpen = CreatePen(PS_SOLID, 1, PEN);
    HBRUSH hbr = CreateSolidBrush(BRUSH);
    HGDIOBJ penOld = SelectObject(hdc, hpen), brushOld = SelectObject(hdc, hbr);
    int rop, i;

    SetBkMode(hdc, OPAQUE);
    for (rop = R2_BLACK; rop <= R2_WHITE; rop++)
    {
        int outline = 0, interior = 0, outside = 0;

        SetROP2(hdc, rop);
        memcpy(g_px, g_bg, sizeof(g_bg));
        ok(Draw(hdc, S_RECTANGLE), "Rectangle with a pen, operation %d: failed\n", rop);
        for (i = 0; i < W * H; i++)
        {
            DWORD now = g_px[i] & 0xFFFFFF;
            int x = i % W, y = i / W;

            if (x < 6 || x > 39 || y < 5 || y > 32)
                outside += now != g_bg[i];
            else if (x == 6 || x == 39 || y == 5 || y == 32)
                outline += now != Combine(rop, g_bg[i], PENPIX);
            else
                interior += now != Combine(rop, g_bg[i], BRUSHPIX);
        }
        ok(outline == 0, "Rectangle with a pen, operation %d: %d pixels of the outline wrong\n", rop, outline);
        ok(interior == 0, "Rectangle with a pen, operation %d: %d pixels of the interior wrong\n", rop, interior);
        ok(outside == 0, "Rectangle with a pen, operation %d: %d other pixels changed\n", rop, outside);
    }

    SelectObject(hdc, penOld);
    SelectObject(hdc, brushOld);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

/* The gaps of a transparent hatch inside Rectangle, away from the outline, under the operations that do not depend on the brush */
static void TestGaps(HDC hdc)
{
    static const struct { const char *name; BOOL gaps; } pens[] =
        { { "CreatePen 1", FALSE }, { "cosmetic pen", FALSE }, { "geometric pen of 1", TRUE }, { "CreatePen 3", TRUE } };
    static const int rops[] = { R2_BLACK, R2_NOT, R2_WHITE };
    LOGBRUSH lb = { BS_SOLID, PEN, 0 };
    HBRUSH hbr = CreateHatchBrush(HS_DIAGCROSS, BRUSH);
    HGDIOBJ brushOld = SelectObject(hdc, hbr);
    int p, r, x, y;

    SetBkMode(hdc, TRANSPARENT);
    for (p = 0; p < _countof(pens); p++)
    {
        HPEN hpen = p == 1 ? ExtCreatePen(PS_COSMETIC | PS_SOLID, 1, &lb, 0, NULL) :
                    p == 2 ? ExtCreatePen(PS_GEOMETRIC | PS_SOLID, 1, &lb, 0, NULL) : CreatePen(PS_SOLID, p == 0 ? 1 : 3, PEN);
        HGDIOBJ penOld = SelectObject(hdc, hpen);

        ok(hpen != NULL, "%s: no pen\n", pens[p].name);
        SetROP2(hdc, R2_COPYPEN);
        memcpy(g_px, g_bg, sizeof(g_bg));
        ok(Draw(hdc, S_RECTANGLE), "%s: failed\n", pens[p].name);
        for (x = 0; x < W * H; x++)
            g_copy[x] = g_px[x] & 0xFFFFFF;

        for (r = 0; r < _countof(rops); r++)
        {
            int gaps = 0, wrong = 0;

            SetROP2(hdc, rops[r]);
            memcpy(g_px, g_bg, sizeof(g_bg));
            ok(Draw(hdc, S_RECTANGLE), "%s, operation %d: failed\n", pens[p].name, rops[r]);
            for (y = 9; y < 29; y++)
            {
                for (x = 10; x < 36; x++)
                {
                    int i = y * W + x;
                    BOOL gap = g_copy[i] == g_bg[i];

                    gaps += gap;
                    wrong += (g_px[i] & 0xFFFFFF) != (gap && pens[p].gaps ? g_bg[i] : Combine(rops[r], g_bg[i], BRUSHPIX));
                }
            }
            ok(gaps > 0, "%s: the brush has no gaps\n", pens[p].name);
            ok(wrong == 0, "%s, operation %d: %d pixels wrong, the brush has %d gaps\n", pens[p].name, rops[r], wrong, gaps);
        }
        SelectObject(hdc, penOld);
        DeleteObject(hpen);
    }

    SelectObject(hdc, brushOld);
    DeleteObject(hbr);
}

START_TEST(ShapeFillRop2)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&g_px, NULL, 0), hbmOld;
    HGDIOBJ penOld, brushOld;
    DWORD x = 1;
    int i, shape, brush;

    if (!hbm)
    {
        skip("No DIB section\n");
        DeleteDC(hdc);
        return;
    }
    hbmOld = SelectObject(hdc, hbm);
    for (i = 0; i < W * H; i++)
    {
        /* Pixels that are all different, and none of a brush colour */
        do
        {
            x = x * 1103515245u + 12345u;
            g_bg[i] = (x >> 7) & 0xFFFFFF;
        } while (g_bg[i] == BRUSHPIX || g_bg[i] == GAPPIX);
    }
    SetBkColor(hdc, GAP);
    penOld = SelectObject(hdc, GetStockObject(NULL_PEN));

    for (brush = 0; brush < B_COUNT; brush++)
    {
        HBRUSH hbr = brush == B_SOLID ? CreateSolidBrush(BRUSH) : CreateHatchBrush(HS_DIAGCROSS, BRUSH);

        brushOld = SelectObject(hdc, hbr);
        /* FillPath and PaintRgn with a transparent hatch are the subject of another test */
        for (shape = 0; shape < (brush == B_HATCH_TRANSPARENT ? S_FILLPATH : S_COUNT); shape++)
            Test(hdc, shape, brush);
        SelectObject(hdc, brushOld);
        DeleteObject(hbr);
    }
    TestOutline(hdc);
    TestGaps(hdc);

    SelectObject(hdc, penOld);
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}
