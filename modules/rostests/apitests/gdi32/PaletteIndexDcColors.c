/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DC brush, the background and the text colour of a DC can be entries of its palette
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) on a 32 bpp DIB section, with the default palette and with a palette of 5 entries.
 */

#include "precomp.h"

#define W 48
#define H 40

static const COLORREF g_color[] =
    { 0x01000001, 0x01000004, 0x01000005, 0x01000006, 0x01000100, 0x01010001, 0x02876543, 0x03000001, 0x81000001, 0x10FF0001,
      0x04000001, 0x08876543, 0x20876543, 0x80876543, 0xFF876543 };
static const COLORREF g_default[_countof(g_color)] =
    { 0x000080, 0x800000, 0x800080, 0x808000, 0x000000, 0x000080, 0x876543, 0x000080, 0x000080, 0x000000,
      0x000001, 0x876543, 0x876543, 0x876543, 0x000000 };
static const COLORREF g_own[_countof(g_color)] =
    { 0x654321, 0xFFFFFF, 0x000000, 0x000000, 0x000000, 0x654321, 0x876543, 0x654321, 0x654321, 0x000000,
      0x000001, 0x876543, 0x876543, 0x876543, 0x000000 };

START_TEST(PaletteIndexDcColors)
{
    static const WORD half[8] = { 0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xF0 };
    struct { WORD version, count; PALETTEENTRY entry[5]; } pal =
        { 0x300, 5, { { 0, 0, 0, 0 }, { 0x21, 0x43, 0x65, 0 }, { 0x87, 0xA9, 0xCB, 0 }, { 0xF0, 0x20, 0x10, 0 }, { 0xFF, 0xFF, 0xFF, 0 } } };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    HPALETTE hpal = CreatePalette((LOGPALETTE *)&pal), hpalOld;
    HDC hdc = CreateCompatibleDC(NULL);
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0), hbmOld = SelectObject(hdc, hbm);
    HBITMAP hbmPattern = CreateBitmap(8, 8, 1, 1, half);
    RECT rect = { 6, 5, 40, 33 };
    HFONT hfont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, 0, 0, 0, NONANTIALIASED_QUALITY, 0, L"Courier New");
    HGDIOBJ hfontOld, hpenOld;
    HPEN hpen;
    COLORREF color;
    unsigned int own, i;
    int x, y, inked, other, hatched;

    ok(hbm != NULL && hpal != NULL && hbmPattern != NULL, "No bitmap or palette\n");
    for (own = 0; own < 2; own++)
    {
        const COLORREF *want = own ? g_own : g_default;
        const char *name = own ? "own palette" : "default palette";

        if (own)
        {
            hpalOld = SelectPalette(hdc, hpal, FALSE);
            RealizePalette(hdc);
        }
        for (i = 0; i < _countof(g_color); i++)
        {
            HGDIOBJ hbrOld = SelectObject(hdc, GetStockObject(DC_BRUSH));
            HBRUSH hbr;

            /* The DC brush */
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            ok(SetDCBrushColor(hdc, g_color[i]) != CLR_INVALID, "SetDCBrushColor failed\n");
            ok(GetDCBrushColor(hdc) == g_color[i], "GetDCBrushColor: 0x%lx\n", GetDCBrushColor(hdc));
            PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
            color = GetPixel(hdc, 20, 20);
            ok(color == want[i], "%s, DC brush 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            SelectObject(hdc, hbrOld);

            /* The background */
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            ok(SetBkColor(hdc, g_color[i]) != CLR_INVALID, "SetBkColor failed\n");
            ok(GetBkColor(hdc) == g_color[i], "GetBkColor: 0x%lx\n", GetBkColor(hdc));
            ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rect, NULL, 0, NULL);
            color = GetPixel(hdc, 20, 20);
            ok(color == want[i], "%s, background 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            SetBkColor(hdc, RGB(0, 0xFF, 0xFF));

            /* The text colour, in a monochrome pattern: the clear bits, on the right half of each 8 pixels */
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            ok(SetTextColor(hdc, g_color[i]) != CLR_INVALID, "SetTextColor failed\n");
            ok(GetTextColor(hdc) == g_color[i], "GetTextColor: 0x%lx\n", GetTextColor(hdc));
            hbr = CreatePatternBrush(hbmPattern);
            hbrOld = SelectObject(hdc, hbr);
            PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
            color = GetPixel(hdc, 22, 20);
            ok(color == want[i], "%s, text colour 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            color = GetPixel(hdc, 18, 20);
            ok(color == RGB(0, 0xFF, 0xFF), "%s, text colour 0x%08lx, the other half: 0x%06lx\n", name, g_color[i], color);
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);

            /* The text colour, in the pixels of letters */
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            SetBkMode(hdc, TRANSPARENT);
            hfontOld = SelectObject(hdc, hfont);
            TextOutW(hdc, 4, 4, L"HMH", 3);
            SelectObject(hdc, hfontOld);
            SetBkMode(hdc, OPAQUE);
            inked = other = 0;
            for (y = 0; y < H; y++)
            {
                for (x = 0; x < W; x++)
                {
                    color = GetPixel(hdc, x, y);
                    if (color == RGB(255, 255, 255))
                        continue;
                    inked++;
                    other += color != want[i];
                }
            }
            ok((inked != 0) == (want[i] != 0xFFFFFF), "%s, text 0x%08lx: %d pixels\n", name, g_color[i], inked);
            ok(other == 0, "%s, text 0x%08lx: %d of %d pixels of another colour\n", name, g_color[i], other, inked);
            SetTextColor(hdc, RGB(0, 0, 0));

            /* The background, in the set bits of a monochrome pattern and in the gaps of a hatch */
            SetBkColor(hdc, g_color[i]);
            for (hatched = 0; hatched < 2; hatched++)
            {
                PatBlt(hdc, 0, 0, W, H, WHITENESS);
                hbr = hatched ? CreateHatchBrush(HS_VERTICAL, RGB(0, 0xFF, 0)) : CreatePatternBrush(hbmPattern);
                hbrOld = SelectObject(hdc, hbr);
                PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
                color = GetPixel(hdc, 18, 20);
                ok(color == want[i], "%s, background 0x%08lx of a %s: 0x%06lx\n", name, g_color[i],
                   hatched ? "hatch" : "pattern", color);
                SelectObject(hdc, hbrOld);
                DeleteObject(hbr);
            }

            /* The background, in the gaps of a hatched wide pen */
            {
                LOGBRUSH lb = { BS_HATCHED, RGB(0, 0xFF, 0), HS_VERTICAL };

                hpen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_FLAT, 12, &lb, 0, NULL);
                hpenOld = SelectObject(hdc, hpen);
                PatBlt(hdc, 0, 0, W, H, WHITENESS);
                MoveToEx(hdc, 6, 20, NULL);
                LineTo(hdc, 40, 20);
                color = GetPixel(hdc, 18, 20);
                ok(color == want[i], "%s, background 0x%08lx of a hatched pen: 0x%06lx\n", name, g_color[i], color);
                SelectObject(hdc, hpenOld);
                DeleteObject(hpen);
            }
            SetBkColor(hdc, RGB(0, 0xFF, 0xFF));

            /* A brush and a pen that are made with the colour */
            hbr = CreateSolidBrush(g_color[i]);
            hbrOld = SelectObject(hdc, hbr);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
            color = GetPixel(hdc, 20, 20);
            ok(color == want[i], "%s, solid brush 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);

            hpen = CreatePen(PS_SOLID, 1, g_color[i]);
            hpenOld = SelectObject(hdc, hpen);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            MoveToEx(hdc, 6, 20, NULL);
            LineTo(hdc, 40, 20);
            color = GetPixel(hdc, 20, 20);
            ok(color == want[i], "%s, pen 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            SelectObject(hdc, hpenOld);
            DeleteObject(hpen);

            /* The DC pen */
            hpenOld = SelectObject(hdc, GetStockObject(DC_PEN));
            ok(SetDCPenColor(hdc, g_color[i]) != CLR_INVALID, "SetDCPenColor failed\n");
            ok(GetDCPenColor(hdc) == g_color[i], "GetDCPenColor: 0x%lx\n", GetDCPenColor(hdc));
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            MoveToEx(hdc, 6, 20, NULL);
            LineTo(hdc, 40, 20);
            color = GetPixel(hdc, 20, 20);
            ok(color == want[i], "%s, DC pen 0x%08lx: 0x%06lx\n", name, g_color[i], color);
            SelectObject(hdc, hpenOld);
        }
        if (own)
            SelectPalette(hdc, hpalOld, FALSE);
    }

    /* On a DIB section of 1 bpp every index is dark in a monochrome pattern, that of a white entry too */
    {
        struct { BITMAPINFOHEADER bih; RGBQUAD color[2]; } mono =
            { { sizeof(BITMAPINFOHEADER), W, -H, 1, 1, BI_RGB }, { { 0, 0, 0, 0 }, { 0xFF, 0xFF, 0xFF, 0 } } };
        HBITMAP hbmMono = CreateDIBSection(hdc, (BITMAPINFO *)&mono, DIB_RGB_COLORS, &bits, NULL, 0);
        HBRUSH hbr = CreatePatternBrush(hbmPattern);
        HGDIOBJ hbrOld;
        int dark = 0;

        ok(hbmMono != NULL, "No bitmap of 1 bpp\n");
        SelectObject(hdc, hbmMono);
        hpalOld = SelectPalette(hdc, hpal, FALSE);
        RealizePalette(hdc);
        PatBlt(hdc, 0, 0, W, H, WHITENESS);
        SetTextColor(hdc, PALETTEINDEX(4));
        SetBkColor(hdc, RGB(0, 0xFF, 0xFF));
        hbrOld = SelectObject(hdc, hbr);
        PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
        for (y = 0; y < H; y++)
        {
            for (x = 0; x < W; x++)
                dark += (GetPixel(hdc, x, y) == RGB(0, 0, 0));
        }
        ok(dark > 34 * 28 / 4, "1 bpp: only %d dark pixels\n", dark);
        SelectObject(hdc, hbrOld);
        DeleteObject(hbr);
        SelectPalette(hdc, hpalOld, FALSE);
        SelectObject(hdc, hbm);
        DeleteObject(hbmMono);
    }

    SelectObject(hdc, hbmOld);
    DeleteObject(hbmPattern);
    DeleteObject(hfont);
    DeleteObject(hpal);
    DeleteObject(hbm);
    DeleteDC(hdc);
}
