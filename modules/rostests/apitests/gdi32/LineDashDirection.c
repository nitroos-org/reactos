/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The dash pattern of a LineTo starts at the point the line starts from, whichever way it goes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Measured on Windows 10 (cosmetic pens of width 1, 128 x 128 DIB, ten lines: right, left, down, up and the diagonals):
 * the on/off string read along the line from its first point is the same for both directions of a line. The pattern
 * always starts there with an "on" run. Segments (on, off, ...): PS_DASH 18 6, PS_DOT 3 3, PS_DASHDOT 9 6 3 6,
 * PS_DASHDOTDOT 9 3 3 3 3 3, user style {3, 2} 9 6 (the units of a user style are tripled).
 */
#define DIM 128

static DWORD *g_bits;

static int IsOn(int x, int y)
{
    return x >= 0 && y >= 0 && x < DIM && y < DIM && (g_bits[y * DIM + x] & 0xFFFFFF) != 0xFFFFFF;
}

static void CheckLine(HDC dc, const char *name, HPEN pen, const int *seg, int nseg, int x0, int y0, int x1, int y1)
{
    int dx = x1 - x0, dy = y1 - y0, adx = abs(dx), ady = abs(dy);
    int xmajor = adx >= ady, n = xmajor ? adx : ady, i, d, bad = 0, first = -1;
    int period = 0, k;
    HGDIOBJ old;

    for (i = 0; i < DIM * DIM; i++)
        g_bits[i] = 0xFFFFFF;
    for (k = 0; k < nseg; k++)
        period += seg[k];

    old = SelectObject(dc, pen);
    MoveToEx(dc, x0, y0, NULL);
    LineTo(dc, x1, y1);
    GdiFlush();
    SelectObject(dc, old);

    for (i = 0; i < n; i++)
    {
        int on = 0, expect, ph = i % period;

        for (k = 0; k < nseg && ph >= seg[k]; k++)
            ph -= seg[k];
        expect = !(k & 1);

        if (xmajor)
        {
            int c = x0 + (dx > 0 ? i : -i);
            int yc = y0 + (int)((double)dy * i / adx + (dy >= 0 ? 0.5 : -0.5));

            for (d = -1; d <= 1; d++)
                on |= IsOn(c, yc + d);
        }
        else
        {
            int c = y0 + (dy > 0 ? i : -i);
            int xc = x0 + (int)((double)dx * i / ady + (dx >= 0 ? 0.5 : -0.5));

            for (d = -1; d <= 1; d++)
                on |= IsOn(xc + d, c);
        }
        if (on != expect)
        {
            bad++;
            if (first < 0)
                first = i;
        }
    }
    ok(bad == 0, "%s (%d,%d)->(%d,%d): %d of %d steps are not as the pattern from the first point, first at step %d\n",
       name, x0, y0, x1, y1, bad, n, first);
}

START_TEST(LineDashDirection)
{
    static const int lines[][4] =
    {
        { 20, 40, 100, 100 }, { 100, 100, 20, 40 }, { 20, 60, 100, 60 }, { 100, 60, 20, 60 },
        { 60, 20, 60, 100 }, { 60, 100, 60, 20 }, { 20, 20, 100, 100 }, { 100, 100, 20, 20 },
        { 20, 100, 100, 20 }, { 100, 20, 20, 100 },
    };
    static const int sDash[] = { 18, 6 }, sDot[] = { 3, 3 }, sDashDot[] = { 9, 6, 3, 6 };
    static const int sDashDotDot[] = { 9, 3, 3, 3, 3, 3 }, sUser[] = { 9, 6 };
    static const struct { const char *name; DWORD style; const int *seg; int nseg; } pens[] =
    {
        { "PS_DASH", PS_DASH, sDash, 2 },
        { "PS_DOT", PS_DOT, sDot, 2 },
        { "PS_DASHDOT", PS_DASHDOT, sDashDot, 4 },
        { "PS_DASHDOTDOT", PS_DASHDOTDOT, sDashDotDot, 6 },
        { "PS_USERSTYLE{3,2}", 0, sUser, 2 },
    };
    BITMAPINFO bi;
    HBITMAP bmp, bmpOld;
    HDC dc;
    int ip, il;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = DIM;
    bi.bmiHeader.biHeight = -DIM;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = CreateCompatibleDC(NULL);
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    if (!dc || !bmp || !g_bits)
    {
        skip("no DIB\n");
        return;
    }
    bmpOld = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    SetROP2(dc, R2_COPYPEN);

    for (ip = 0; ip < (int)_countof(pens); ip++)
    {
        HPEN pen;

        if (pens[ip].style)
            pen = CreatePen(pens[ip].style, 1, RGB(0, 0, 0));
        else
        {
            static const DWORD us[2] = { 3, 2 };
            LOGBRUSH lb = { BS_SOLID, RGB(0, 0, 0), 0 };

            pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 2, us);
        }
        ok(pen != NULL, "%s: no pen\n", pens[ip].name);
        if (!pen)
            continue;
        for (il = 0; il < (int)_countof(lines); il++)
            CheckLine(dc, pens[ip].name, pen, pens[ip].seg, pens[ip].nseg, lines[il][0], lines[il][1], lines[il][2],
                      lines[il][3]);
        DeleteObject(pen);
    }

    SelectObject(dc, bmpOld);
    DeleteObject(bmp);
    DeleteDC(dc);
}
