/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LineTo, Polyline and Rectangle with a pen of width 1 combine the pen with the pixels by the
 *              raster operation of the DC (SetROP2)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The meaning of each ROP2 code is documented. The pixels a line covers are those that a R2_COPYPEN line covers
 * with the same pen; every one of them must hold the documented result, every other pixel must be unchanged,
 * and a second line must give the operation applied twice (R2_NOT, R2_XORPEN and R2_NOTXORPEN restore what was
 * there before). The exact pixels of a line are not measured on Windows here: only the set that a copy line
 * covers is used.
 */

#include "precomp.h"

#define W 64
#define H 48
#define PEN RGB(200, 100, 50)
#define PENPIX 0x00C86432

enum { P_HLINE, P_VLINE, P_DIAG, P_DIAG2, P_POLY, P_RECT, P_COUNT };

static const char *g_primname[P_COUNT] = { "hline", "vline", "diag", "diag2", "polyline", "rectangle" };
static const int g_rop[8] = { R2_COPYPEN, R2_NOT, R2_XORPEN, R2_NOTXORPEN, R2_BLACK, R2_WHITE, R2_NOP, R2_MERGEPEN };
static const char *g_ropname[8] = { "COPYPEN", "NOT", "XORPEN", "NOTXORPEN", "BLACK", "WHITE", "NOP", "MERGEPEN" };

static DWORD g_bg[W * H];

static DWORD Expect(int rop, DWORD d)
{
    switch (rop)
    {
        case R2_NOT: return ~d & 0xFFFFFF;
        case R2_XORPEN: return (d ^ PENPIX) & 0xFFFFFF;
        case R2_NOTXORPEN: return ~(d ^ PENPIX) & 0xFFFFFF;
        case R2_BLACK: return 0;
        case R2_WHITE: return 0xFFFFFF;
        case R2_NOP: return d;
        case R2_MERGEPEN: return (d | PENPIX) & 0xFFFFFF;
        default: return PENPIX;
    }
}

static void Draw(HDC dc, int prim)
{
    POINT pt[4] = { { 4, 40 }, { 20, 8 }, { 40, 30 }, { 58, 6 } };

    switch (prim)
    {
        case P_HLINE: MoveToEx(dc, 3, 12, NULL); LineTo(dc, 60, 12); break;
        case P_VLINE: MoveToEx(dc, 30, 2, NULL); LineTo(dc, 30, 44); break;
        case P_DIAG: MoveToEx(dc, 4, 4, NULL); LineTo(dc, 58, 42); break;
        case P_DIAG2: MoveToEx(dc, 60, 5, NULL); LineTo(dc, 6, 44); break;
        case P_POLY: Polyline(dc, pt, 4); break;
        case P_RECT:
        {
            HGDIOBJ old = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, 8, 6, 55, 40);
            SelectObject(dc, old);
            break;
        }
    }
}

/* A DIB section DC that carries pixels to and from the bitmap that is drawn on */
static HDC g_xfer;
static DWORD *g_xbits;

static void Put(HDC dc)
{
    memcpy(g_xbits, g_bg, sizeof(g_bg));
    GdiFlush();
    BitBlt(dc, 0, 0, W, H, g_xfer, 0, 0, SRCCOPY);
}

static void Get(HDC dc, DWORD *out)
{
    BitBlt(g_xfer, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    GdiFlush();
    memcpy(out, g_xbits, sizeof(g_bg));
}

/* The dashed case is asserted with a transparent background (the gaps stay as they are). What Windows draws in the
   gaps under the opaque background mode with a raster operation is not measured: that variant is only traced. */
#define OKB(cond, ...) \
    do { \
        if (bk == 0) ok(cond, __VA_ARGS__); \
        else if (!(cond)) { trace("opaque gaps, not asserted: "); trace(__VA_ARGS__); } \
    } while (0)

static void RunEnv(BOOL dib)
{
    static DWORD a1[W * H], a2[W * H], cover[W * H];
    const char *env = dib ? "dib" : "ddb";
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi;
    HBITMAP bm, oldbm;
    int dash, prim, mi, i, bk;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    if (dib)
    {
        void *bits = NULL;
        bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    }
    else
    {
        HDC screen = GetDC(NULL);
        bm = CreateCompatibleBitmap(screen, W, H);
        ReleaseDC(NULL, screen);
    }
    ok(bm != NULL, "%s: no bitmap\n", env);
    if (!bm)
    {
        DeleteDC(dc);
        return;
    }
    oldbm = SelectObject(dc, bm);

    if (!dib && GetDeviceCaps(dc, BITSPIXEL) != 32)
    {
        skip("%s: the screen is not 32 bpp\n", env);
        SelectObject(dc, oldbm);
        DeleteObject(bm);
        DeleteDC(dc);
        return;
    }

    for (dash = 0; dash < 2; dash++)
    for (prim = 0; prim < P_COUNT; prim++)
    {
        HPEN pen = CreatePen(dash ? PS_DASH : PS_SOLID, 1, PEN);
        HGDIOBJ oldpen = SelectObject(dc, pen);
        int covered = 0;

        for (bk = 0; bk < (dash ? 2 : 1); bk++)
        {
        SetBkMode(dc, (dash && bk == 0) ? TRANSPARENT : OPAQUE);
        covered = 0;
        SetROP2(dc, R2_COPYPEN);
        Put(dc);
        Draw(dc, prim);
        Get(dc, a1);
        for (i = 0; i < W * H; i++)
        {
            cover[i] = ((a1[i] & 0xFFFFFF) != (g_bg[i] & 0xFFFFFF));
            covered += cover[i];
        }
        OKB(covered > 20, "%s %s: a copy line covers %d pixels\n", env, g_primname[prim], covered);

        for (mi = 1; mi < 8; mi++)
        {
            int bad1 = 0, bad2 = 0, stray = 0;

            SetROP2(dc, g_rop[mi]);
            Put(dc);
            Draw(dc, prim);
            Get(dc, a1);
            Draw(dc, prim);
            Get(dc, a2);
            for (i = 0; i < W * H; i++)
            {
                DWORD d = g_bg[i] & 0xFFFFFF;

                if (cover[i])
                {
                    if ((a1[i] & 0xFFFFFF) != Expect(g_rop[mi], d))
                        bad1++;
                    if ((a2[i] & 0xFFFFFF) != Expect(g_rop[mi], Expect(g_rop[mi], d)))
                        bad2++;
                }
                else if ((a1[i] & 0xFFFFFF) != d || (a2[i] & 0xFFFFFF) != d)
                {
                    stray++;
                }
            }
            OKB(bad1 == 0, "%s %s %s %s: %d of %d pixels do not hold the result of the operation\n",
               env, g_primname[prim], dash ? "dashed" : "solid", g_ropname[mi], bad1, covered);
            OKB(bad2 == 0, "%s %s %s %s: %d pixels wrong after a second line\n",
               env, g_primname[prim], dash ? "dashed" : "solid", g_ropname[mi], bad2);
            OKB(stray == 0, "%s %s %s %s: %d pixels changed outside the line\n",
               env, g_primname[prim], dash ? "dashed" : "solid", g_ropname[mi], stray);
        }

        }
        SetBkMode(dc, OPAQUE);
        SelectObject(dc, oldpen);
        DeleteObject(pen);
    }

    SelectObject(dc, oldbm);
    DeleteObject(bm);
    DeleteDC(dc);
}

START_TEST(LineRop2)
{
    BITMAPINFO bi;
    HBITMAP xbm, oldx;
    void *bits = NULL;
    int i;

    for (i = 0; i < W * H; i++)
        g_bg[i] = ((i * 2654435761u) >> 8) & 0xFFFFFF;

    g_xfer = CreateCompatibleDC(NULL);
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    xbm = CreateDIBSection(g_xfer, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!xbm || !bits)
    {
        skip("no DIB section\n");
        DeleteDC(g_xfer);
        return;
    }
    g_xbits = bits;
    oldx = SelectObject(g_xfer, xbm);

    RunEnv(TRUE);
    RunEnv(FALSE);

    SelectObject(g_xfer, oldx);
    DeleteObject(xbm);
    DeleteDC(g_xfer);
}
