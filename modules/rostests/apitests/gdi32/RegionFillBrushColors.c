/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FillRgn, PaintRgn, FrameRgn and FillPath draw a hatched or monochrome pattern brush in the colours of the DC
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The gaps of a hatched brush are documented to have the background colour of the DC (in the opaque background mode),
 * the clear bits of a monochrome pattern its text colour and the set ones its background colour. All functions that
 * fill with such a brush must give what PatBlt gives with it.
 *
 * A solid brush on a 1 bpp DIB section gives the colours that Windows 10 gives.
 */

#include "precomp.h"

#define W 32
#define H 24
#define LINE RGB(0xC6, 0x29, 0x10)
#define GAP RGB(0x21, 0x94, 0xE7)
#define INK RGB(0x08, 0x52, 0x31)

enum { FILL_FILLRGN, FILL_PAINTRGN, FILL_FRAMERGN, FILL_PATH, FILL_COUNT };
static const char *g_fill[FILL_COUNT] = { "FillRgn", "PaintRgn", "FrameRgn", "FillPath" };

static BOOL Fill(HDC hdc, int fill, HBRUSH hbr)
{
    HRGN hrgn;
    BOOL ret = FALSE;

    if (fill == FILL_PATH)
    {
        /* The right and bottom edges of a path are not filled */
        return BeginPath(hdc) && MoveToEx(hdc, 0, 0, NULL) && LineTo(hdc, W, 0) && LineTo(hdc, W, H) && LineTo(hdc, 0, H) &&
               CloseFigure(hdc) && EndPath(hdc) && FillPath(hdc);
    }
    hrgn = CreateRectRgn(0, 0, W, H);
    if (fill == FILL_FILLRGN)
        ret = FillRgn(hdc, hrgn, hbr);
    else if (fill == FILL_PAINTRGN)
        ret = PaintRgn(hdc, hrgn);
    else if (fill == FILL_FRAMERGN)
        ret = FrameRgn(hdc, hrgn, hbr, W, H);
    DeleteObject(hrgn);
    return ret;
}

/* FillRgn and PaintRgn with a solid brush on a black and white DIB section, with three background colours */
static void TestSolidMono(void)
{
    static const COLORREF colors[] = { 0x000000, 0xFFFFFF, 0x404040, 0xC0C0C0, 0x0000FF, 0x204060, PALETTERGB(0x21, 0x43, 0x65) };
    static const COLORREF backs[] = { 0xFFFFFF, 0xC0C0C0, 0x204060 };
    struct { BITMAPINFOHEADER bmiHeader; DWORD bmiColors[2]; } bmi =
        { { sizeof(BITMAPINFOHEADER), W, -H, 1, 1, BI_RGB }, { 0x000000, 0xFFFFFF } };
    HDC hdc = CreateCompatibleDC(NULL);
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0), hbmOld;
    int i, back, fill;

    ok(hbm != NULL, "No DIB section of 1 bpp\n");
    if (!hbm)
    {
        DeleteDC(hdc);
        return;
    }
    hbmOld = SelectObject(hdc, hbm);
    for (i = 0; i < (int)_countof(colors); i++)
    {
        HBRUSH hbr = CreateSolidBrush(colors[i]), hbrOld = SelectObject(hdc, hbr);
        COLORREF expected = colors[i] == 0xFFFFFF ? 0xFFFFFF : 0x000000, got;

        for (back = 0; back < (int)_countof(backs); back++)
        {
            SetBkColor(hdc, backs[back]);
            for (fill = FILL_FILLRGN; fill <= FILL_PAINTRGN; fill++)
            {
                PatBlt(hdc, 0, 0, W, H, expected ? BLACKNESS : WHITENESS);
                ok(Fill(hdc, fill, hbr), "1 bpp 0x%lx %s: failed\n", colors[i], g_fill[fill]);
                got = GetPixel(hdc, 9, 9);
                ok(got == expected, "1 bpp 0x%lx %s, background 0x%lx: got 0x%lx, expected 0x%lx\n", colors[i], g_fill[fill],
                   backs[back], got, expected);
            }
        }
        SelectObject(hdc, hbrOld);
        DeleteObject(hbr);
    }
    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

START_TEST(RegionFillBrushColors)
{
    static const WORD pattern[8] = { 0x0F, 0x1E, 0x3C, 0x78, 0xF0, 0xE1, 0xC3, 0x87 };
    static const WORD depths[] = { 32, 24, 16 };
    static DWORD want[W * H];
    int d, brush, fill, i, bad;

    for (d = 0; d < (int)_countof(depths); d++)
    {
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, depths[d], BI_RGB } };
        ULONG cb = ((W * depths[d] + 31) / 32) * 4 * H;
        HDC hdc = CreateCompatibleDC(NULL);
        BYTE *bits;
        HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0), hbmOld, hbmPattern;

        if (!hbm)
        {
            skip("No DIB section of %u bpp\n", depths[d]);
            DeleteDC(hdc);
            continue;
        }
        hbmOld = SelectObject(hdc, hbm);
        hbmPattern = CreateBitmap(8, 8, 1, 1, pattern);
        SetBkColor(hdc, GAP);
        SetTextColor(hdc, INK);
        SetBkMode(hdc, OPAQUE);

        for (brush = 0; brush < 2; brush++)
        {
            HBRUSH hbr = brush ? CreatePatternBrush(hbmPattern) : CreateHatchBrush(HS_CROSS, LINE), hbrOld = SelectObject(hdc, hbr);
            const char *name = brush ? "monochrome pattern" : "hatched";
            COLORREF c0, c1;

            memset(bits, 0x55, cb);
            ok(PatBlt(hdc, 0, 0, W, H, PATCOPY), "PatBlt failed\n");
            GdiFlush();
            memcpy(want, bits, cb);
            c0 = GetPixel(hdc, 0, 0);
            c1 = GetPixel(hdc, 4, 0);
            ok(c0 != c1, "%u bpp %s: PatBlt drew one colour 0x%lx\n", depths[d], name, c0);

            for (fill = 0; fill < FILL_COUNT; fill++)
            {
                memset(bits, 0x55, cb);
                ok(Fill(hdc, fill, hbr), "%u bpp %s %s: failed\n", depths[d], name, g_fill[fill]);
                GdiFlush();
                for (bad = i = 0; i < (int)cb; i++)
                    bad += bits[i] != ((BYTE *)want)[i];
                ok(bad == 0, "%u bpp %s %s: %d of %lu bytes are not those of PatBlt (pixels 0x%lx 0x%lx, expected 0x%lx 0x%lx)\n",
                   depths[d], name, g_fill[fill], bad, cb, GetPixel(hdc, 0, 0), GetPixel(hdc, 4, 0), c0, c1);
            }
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);
        }
        DeleteObject(hbmPattern);
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdc);
    }

    TestSolidMono();
}
