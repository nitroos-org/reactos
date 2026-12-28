/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Wide pens: the pixels of ellipses, arcs, pies, chords, round rectangles, polylines, polygons and Beziers
 *              drawn from a fixed pseudo random sequence, as one hash for each kind of shape
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The hashes are values of the pixels the code produced when the test was written (FNV-1a over the pixels of a 160x160
 * 32 bpp DIB after each shape, combined): they pin the shapes of the wide-pen outline and the joins, caps and miter
 * limits of geometric pens, so that a change of the code that widens a path shows as a change of a hash.
 */

#include "precomp.h"

#define DIM 160
#define PER_KIND 250

static DWORD *g_bits;
static ULONGLONG g_rs = 88172645463325252ULL;

static unsigned Rnd(void)
{
    g_rs ^= g_rs << 13;
    g_rs ^= g_rs >> 7;
    g_rs ^= g_rs << 17;
    return (unsigned)(g_rs >> 16);
}

static int RR(int lo, int hi)
{
    return lo + (int)(Rnd() % (unsigned)(hi - lo + 1));
}

static DWORD HashImage(void)
{
    DWORD h = 2166136261u;
    int i;

    for (i = 0; i < DIM * DIM; i++)
        h = (h ^ (g_bits[i] & 0xFFFFFF)) * 16777619u;
    return h;
}

typedef enum { K_ELLIPSE, K_ELLIPSE_BRUSH, K_ARC, K_PIE, K_CHORD, K_ROUNDRECT, K_POLYLINE, K_POLYGON, K_BEZIER, K_COUNT } KIND;

static const char *const g_names[K_COUNT] =
    { "ellipse", "ellipse+brush", "arc", "pie", "chord", "roundrect", "polyline", "polygon", "bezier" };

/* The hash of the kind, combined over its shapes (the values the shapes had when the test was written) */
static const DWORD g_expected[K_COUNT] =
{
    0x7ae5a5c8, 0x59988d46, 0xb1e31306, 0x712366a7, 0xfea22402, 0x34c19595, 0x8d50666e, 0x0635c540, 0xba7427c7
};

static DWORD DrawKind(HDC hdc, KIND kind)
{
    DWORD combined = 2166136261u;
    int i;
    static const DWORD joins[3] = { PS_JOIN_ROUND, PS_JOIN_BEVEL, PS_JOIN_MITER };
    static const DWORD caps[3] = { PS_ENDCAP_ROUND, PS_ENDCAP_SQUARE, PS_ENDCAP_FLAT };

    for (i = 0; i < PER_KIND; i++)
    {
        int x1 = RR(-10, DIM - 10), y1 = RR(-10, DIM - 10), w = RR(2, 120), h = RR(2, 120);
        int pw = RR(2, 14);
        LOGBRUSH lb;
        HPEN hpen;
        HBRUSH hbr = NULL;
        HGDIOBJ hpenOld, hbrOld;
        POINT pt[8];
        int k, n;

        ZeroMemory(g_bits, DIM * DIM * sizeof(DWORD));
        lb.lbStyle = BS_SOLID;
        lb.lbColor = RGB(255, 255, 255);
        lb.lbHatch = 0;
        if (kind >= K_POLYLINE)
            hpen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | joins[Rnd() % 3] | caps[Rnd() % 3], pw, &lb, 0, NULL);
        else
            hpen = CreatePen(PS_SOLID, pw, RGB(255, 255, 255));
        if (kind == K_ELLIPSE_BRUSH || ((kind == K_PIE || kind == K_CHORD || kind == K_ROUNDRECT || kind >= K_POLYGON) && (Rnd() & 1)))
            hbr = CreateSolidBrush(RGB(200, 30, 30));
        if (kind >= K_POLYLINE)
            SetMiterLimit(hdc, (Rnd() % 4 == 0) ? (FLOAT)RR(1, 10) : 10.0f, NULL);

        hpenOld = SelectObject(hdc, hpen);
        hbrOld = SelectObject(hdc, hbr ? (HGDIOBJ)hbr : GetStockObject(NULL_BRUSH));

        switch (kind)
        {
            case K_ELLIPSE:
            case K_ELLIPSE_BRUSH:
                Ellipse(hdc, x1, y1, x1 + w, y1 + h);
                break;
            case K_ARC:
            {
                int a = RR(0, DIM), b = RR(0, DIM), c = RR(0, DIM), d = RR(0, DIM);
                Arc(hdc, x1, y1, x1 + w, y1 + h, a, b, c, d);
                break;
            }
            case K_PIE:
            {
                int a = RR(0, DIM), b = RR(0, DIM), c = RR(0, DIM), d = RR(0, DIM);
                Pie(hdc, x1, y1, x1 + w, y1 + h, a, b, c, d);
                break;
            }
            case K_CHORD:
            {
                int a = RR(0, DIM), b = RR(0, DIM), c = RR(0, DIM), d = RR(0, DIM);
                Chord(hdc, x1, y1, x1 + w, y1 + h, a, b, c, d);
                break;
            }
            case K_ROUNDRECT:
            {
                int ew = RR(1, 60), eh = RR(1, 60);
                RoundRect(hdc, x1, y1, x1 + w, y1 + h, ew, eh);
                break;
            }
            case K_POLYLINE:
            case K_POLYGON:
                n = RR(2, 7);
                for (k = 0; k < n; k++)
                {
                    pt[k].x = RR(-10, DIM + 10);
                    pt[k].y = RR(-10, DIM + 10);
                }
                if (Rnd() % 3 == 0)
                    pt[n - 1] = pt[0];
                if (kind == K_POLYLINE)
                    Polyline(hdc, pt, n);
                else
                    Polygon(hdc, pt, n > 2 ? n : 3);
                break;
            default:
                n = RR(0, 1) ? 4 : 7;
                for (k = 0; k < n; k++)
                {
                    pt[k].x = RR(-10, DIM + 10);
                    pt[k].y = RR(-10, DIM + 10);
                }
                PolyBezier(hdc, pt, n);
                break;
        }
        GdiFlush();
        combined = (combined ^ HashImage()) * 16777619u;

        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hpenOld);
        DeleteObject(hpen);
        if (hbr)
            DeleteObject(hbr);
    }
    return combined;
}

START_TEST(WidePenShapes)
{
    BITMAPINFO bmi;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    int kind;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIM;
    bmi.bmiHeader.biHeight = -DIM;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    if (!hdc || !hbmp || !g_bits)
    {
        skip("no bitmap\n");
        if (hbmp) DeleteObject(hbmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    hbmpOld = SelectObject(hdc, hbmp);

    for (kind = 0; kind < K_COUNT; kind++)
    {
        DWORD hash = DrawKind(hdc, (KIND)kind);

        ok(hash == g_expected[kind], "%s: hash %08lx, expected %08lx\n", g_names[kind], hash, g_expected[kind]);
    }

    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
}
