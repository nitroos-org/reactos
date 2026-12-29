/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Brushes and wide pens made with palette indices are drawn in the colours of the palette of the DC
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045) on a 32 bpp surface with a palette of four entries selected into the DC.
 */

#include "precomp.h"

#define W 48
#define H 40
#define GAP RGB(0x21, 0x94, 0xE7)
#define INK RGB(0x08, 0x52, 0x31)
#define ENTRY1 RGB(0x21, 0x43, 0x65)
#define ENTRY2 RGB(0x87, 0xA9, 0xCB)
#define PAPER RGB(0xFF, 0xFF, 0xFF)

enum { SOLID, HATCHED, DIB, BRUSH_COUNT };
static const char *g_brush[BRUSH_COUNT] = { "solid", "hatched", "DIB_PAL_COLORS" };

enum { PATBLT, FILLRGN, PAINTRGN, FRAMERGN, FILLPATH, ELLIPSE, PEN_ELLIPSE, PEN_LINE, DRAW_COUNT };
static const char *g_draw[DRAW_COUNT] = { "PatBlt", "FillRgn", "PaintRgn", "FrameRgn", "FillPath", "Ellipse", "Ellipse of a wide pen",
                                          "LineTo of a wide pen" };

static HBRUSH CreatePaletteDibBrush(void)
{
    struct { BITMAPINFOHEADER bih; WORD index[2]; DWORD bits[8]; } dib = { { sizeof(BITMAPINFOHEADER), 8, 8, 1, 1, BI_RGB } };
    int i;

    dib.index[0] = 1;
    dib.index[1] = 2;
    for (i = 0; i < 8; i++)
        dib.bits[i] = (i & 1) ? 0x0F : 0x3C;
    return CreateDIBPatternBrushPt(&dib, DIB_PAL_COLORS);
}

static void Draw(HDC hdc, int draw, HBRUSH hbr, HPEN hpen)
{
    HGDIOBJ hpenOld = SelectObject(hdc, draw >= PEN_ELLIPSE ? hpen : GetStockObject(NULL_PEN));
    HGDIOBJ hbrOld = SelectObject(hdc, draw >= PEN_ELLIPSE ? GetStockObject(NULL_BRUSH) : hbr);
    HRGN hrgn = draw == FRAMERGN ? CreateEllipticRgn(6, 5, 40, 33) : CreateRectRgn(6, 5, 40, 33);
    BOOL ret = FALSE;

    switch (draw)
    {
        case PATBLT: ret = PatBlt(hdc, 6, 5, 34, 28, PATCOPY); break;
        case FILLRGN: ret = FillRgn(hdc, hrgn, hbr); break;
        case PAINTRGN: ret = PaintRgn(hdc, hrgn); break;
        case FRAMERGN: ret = FrameRgn(hdc, hrgn, hbr, 5, 5); break;
        case FILLPATH: ret = BeginPath(hdc) && Rectangle(hdc, 6, 5, 40, 33) && EndPath(hdc) && FillPath(hdc); break;
        case ELLIPSE: case PEN_ELLIPSE: ret = Ellipse(hdc, 6, 5, 40, 33); break;
        case PEN_LINE: ret = MoveToEx(hdc, 8, 8, NULL) && LineTo(hdc, 38, 30); break;
    }
    ok(ret, "%s failed\n", g_draw[draw]);
    DeleteObject(hrgn);
    SelectObject(hdc, hbrOld);
    SelectObject(hdc, hpenOld);
}

static HBRUSH CreateIndexPatternBrush(int bpp, WORD first, WORD second)
{
    struct { BITMAPINFOHEADER bih; WORD index[16]; DWORD bits[8]; } dib = { { sizeof(BITMAPINFOHEADER), 8, 8, 1, 0, BI_RGB } };
    DWORD *bits = bpp == 1 ? (DWORD *)&dib.index[2] : dib.bits;
    int i;

    dib.bih.biBitCount = bpp;
    dib.index[0] = first;
    dib.index[1] = second;
    for (i = 0; i < 8; i++)
        bits[i] = bpp == 1 ? ((i & 1) ? 0xF0 : 0x3C) : ((i & 1) ? 0x00001111 : 0x11110000);
    return CreateDIBPatternBrushPt(&dib, DIB_PAL_COLORS);
}

/* Measured on Windows 10 (build 19045): a pattern of palette indices is plain on a surface of 1 bpp, in the darker colour,
   for any of these indices, with 5 entries in the palette of the DC */
static void Test_OneBpp(void)
{
    static const struct { const char *name; COLORREF dark, light; } target[] =
    {
        { "bitmap", RGB(0, 0, 0), RGB(255, 255, 255) },
        { "black and white DIB section", RGB(0, 0, 0), RGB(255, 255, 255) },
        { "coloured DIB section", RGB(0x20, 0x40, 0x60), RGB(0xE0, 0xC0, 0xA0) },
    };
    static const WORD index[][2] = { { 1, 2 }, { 0, 4 }, { 4, 0 }, { 3, 3 }, { 5, 6 } };
    static const COLORREF hatch[] = { 0x000000, 0xFFFFFF, 0x0000FF, 0x204060, 0xE0C0A0, PALETTERGB(0x87, 0xA9, 0xCB) };
    static const struct { COLORREF color; BOOL dark; } back[] =
        { { 0xFFFFFF, FALSE }, { 0x000000, TRUE }, { 0xC0C0C0, FALSE }, { 0x0000FF, TRUE }, { 0x204060, TRUE }, { 0xE0C0A0, FALSE } };
    static const struct { COLORREF text, background; } pair[] =
    {
        { 0x00FF00, 0x000000 }, { 0x000000, 0x000000 }, { 0xFFFFFF, 0xFFFFFF }, { 0x00FF00, 0x00FF00 }, { 0x604020, 0x604020 },
        { 0x000001, 0x000001 }, { 0x000001, 0x000000 }, { 0x000000, 0x000001 }, { 0x000000, 0xFFFFFF }, { 0xFFFFFF, 0x000000 },
        { 0x604020, 0x000000 }, { 0x000000, 0x604020 },
        /* These were measured with the bitmap only */
        { PALETTERGB(60, 40, 20), PALETTERGB(60, 40, 20) }, { PALETTERGB(60, 40, 20), 0x000000 }, { PALETTEINDEX(1), 0x000000 },
        { 0x000000, PALETTEINDEX(0) }, { 0x10FF0001, 0x000000 }, { PALETTERGB(0, 0, 0), 0x000000 }
    };
    struct { WORD version, count; PALETTEENTRY entry[5]; } pal =
        { 0x300, 5, { { 0, 0, 0, 0 }, { 0x21, 0x43, 0x65, 0 }, { 0x87, 0xA9, 0xCB, 0 }, { 0xF0, 0x20, 0x10, 0 }, { 0xFF, 0xFF, 0xFF, 0 } } };
    HPALETTE hpal = CreatePalette((LOGPALETTE *)&pal);
    HDC hdc = CreateCompatibleDC(NULL);
    unsigned int t, i, draw;
    int bpp, x, y;

    ok(hpal != NULL, "No palette\n");
    for (t = 0; t < _countof(target); t++)
    {
        struct { BITMAPINFOHEADER bih; RGBQUAD color[2]; } bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 1, BI_RGB } };
        void *bits;
        HBITMAP hbm, hbmOld;
        HPALETTE hpalOld;

        for (i = 0; i < 2; i++)
        {
            COLORREF color = i ? target[t].light : target[t].dark;

            bmi.color[i].rgbRed = GetRValue(color);
            bmi.color[i].rgbGreen = GetGValue(color);
            bmi.color[i].rgbBlue = GetBValue(color);
        }
        hbm = t == 0 ? CreateBitmap(W, H, 1, 1, NULL) :
                       CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        ok(hbm != NULL, "%s: no bitmap\n", target[t].name);
        hbmOld = SelectObject(hdc, hbm);
        hpalOld = SelectPalette(hdc, hpal, FALSE);
        RealizePalette(hdc);
        SetTextColor(hdc, RGB(0, 0xFF, 0));
        SetBkColor(hdc, RGB(0, 0xFF, 0xFF));
        SetBkMode(hdc, OPAQUE);

        for (i = 0; i < _countof(index); i++)
        {
            for (bpp = 1; bpp <= 4; bpp += 3)
            {
                HBRUSH hbr = CreateIndexPatternBrush(bpp, index[i][0], index[i][1]);

                ok(hbr != NULL, "No brush\n");
                for (draw = PATBLT; draw <= FILLRGN; draw++)
                {
                    int wrong = 0;

                    PatBlt(hdc, 0, 0, W, H, WHITENESS);
                    Draw(hdc, draw, hbr, NULL);
                    for (y = 0; y < H; y++)
                    {
                        for (x = 0; x < W; x++)
                        {
                            BOOL inside = x >= 6 && x < 40 && y >= 5 && y < 33;

                            if (GetPixel(hdc, x, y) != (inside ? target[t].dark : target[t].light))
                                wrong++;
                        }
                    }
                    ok(wrong == 0, "%s, %s, %d bpp, indices %u and %u: %d wrong pixels\n", target[t].name, g_draw[draw], bpp,
                       index[i][0], index[i][1], wrong);
                }
                DeleteObject(hbr);
            }
        }

        /* The lines of a hatch have the colour that the background has not, whatever the entry. Here the background is
           nearest to the light colour of the first two targets and to the dark colour of the last one */
        for (i = 0; i < 6; i++)
        {
            HBRUSH hbr = CreateHatchBrush(HS_CROSS, PALETTEINDEX(i));
            COLORREF line = t == 2 ? target[t].light : target[t].dark;
            int lines = 0;

            ok(hbr != NULL, "No brush\n");
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            Draw(hdc, PATBLT, hbr, NULL);
            for (y = 5; y < 33; y++)
            {
                for (x = 6; x < 40; x++)
                {
                    if (GetPixel(hdc, x, y) == line)
                        lines++;
                }
            }
            ok(lines > 100 && lines < 400, "%s, hatch of entry %u: %d pixels in the lines\n", target[t].name, i, lines);
            DeleteObject(hbr);
        }

        /* A pattern of palette indices is plain for all other colours too, but not when text and background are the same
           COLORREF */
        for (i = 0; i < 6 * (_countof(pair) - (t == 0 ? 0 : 6)); i++)
        {
            static const int count[] = { 376, 376, 344, 360, 360, 360 };
            const WORD *entry = index[i % 3];
            COLORREF text = pair[i / 6].text, background = pair[i / 6].background;
            int dark = 0, want = text == background ? count[i % 6] : 720;
            HBRUSH hbr;

            bpp = (i % 6) < 3 ? 1 : 4;
            hbr = CreateIndexPatternBrush(bpp, entry[0], entry[1]);
            SetTextColor(hdc, text);
            SetBkColor(hdc, background);
            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            SelectObject(hdc, hbr);
            PatBlt(hdc, 5, 4, 45, 16, PATCOPY);
            SelectObject(hdc, GetStockObject(WHITE_BRUSH));
            for (y = 4; y < 20; y++)
            {
                /* 45 columns were counted. The last two are outside of this bitmap, they are the same as those 8 before */
                for (x = 5; x < 50; x++)
                    dark += GetPixel(hdc, x < W ? x : x - 8, y) == target[t].dark;
            }
            ok(dark == want, "%s, text %06lx, background %06lx, %d bpp, indices %u and %u: %d dark pixels, expected %d\n",
               target[t].name, text, background, bpp, entry[0], entry[1], dark, want);
            DeleteObject(hbr);
        }
        SetTextColor(hdc, RGB(0, 0xFF, 0));

        /* The lines of a hatch of any colour are the opposite of the background, but for the colour of the background */
        for (i = 0; t != 0 && i < _countof(hatch); i++)
        {
            unsigned int b;

            for (b = 0; b < _countof(back); b++)
            {
                HBRUSH hbr = CreateHatchBrush(HS_CROSS, hatch[i]);
                int dark = 0, want = back[b].dark ? 560 : 160;

                if (hatch[i] == back[b].color)
                    want = back[b].dark ? 720 : 0;
                SetBkColor(hdc, back[b].color);
                PatBlt(hdc, 0, 0, W, H, WHITENESS);
                SelectObject(hdc, hbr);
                PatBlt(hdc, 2, 4, 45, 16, PATCOPY);
                SelectObject(hdc, GetStockObject(WHITE_BRUSH));
                for (y = 4; y < 20; y++)
                {
                    for (x = 2; x < 47; x++)
                        dark += GetPixel(hdc, x, y) == target[t].dark;
                }
                /* 45 columns hold 5 or 6 of the vertical lines */
                ok(abs(dark - want) <= 16, "%s, hatch 0x%06lx on 0x%06lx: %d dark pixels, expected %d\n", target[t].name,
                   hatch[i], back[b].color, dark, want);
                DeleteObject(hbr);
            }
        }
        SelectPalette(hdc, hpalOld, FALSE);
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
    }
    DeleteDC(hdc);
    DeleteObject(hpal);
}

/* Measured on Windows 10 (build 19045) on a 32 bpp DIB section with 5 entries in the palette of the DC */
static void Test_ColorForms(void)
{
    static const struct { COLORREF color, want; } form[] =
    {
        { 0x01000001, RGB(0x21, 0x43, 0x65) }, { 0x03000001, RGB(0x21, 0x43, 0x65) }, { 0x81000001, RGB(0x21, 0x43, 0x65) },
        { 0x01010001, RGB(0x21, 0x43, 0x65) }, { 0x01000005, RGB(0, 0, 0) }, { 0x01000100, RGB(0, 0, 0) },
        { 0x02876543, 0x876543 }, { 0x10FF0001, RGB(0, 0, 0) },
    };
    struct { WORD version, count; PALETTEENTRY entry[5]; } pal =
        { 0x300, 5, { { 0, 0, 0, 0 }, { 0x21, 0x43, 0x65, 0 }, { 0x87, 0xA9, 0xCB, 0 }, { 0xF0, 0x20, 0x10, 0 }, { 0xFF, 0xFF, 0xFF, 0 } } };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    HPALETTE hpal = CreatePalette((LOGPALETTE *)&pal), hpalOld;
    HDC hdc = CreateCompatibleDC(NULL);
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0), hbmOld = SelectObject(hdc, hbm);
    unsigned int i;

    hpalOld = SelectPalette(hdc, hpal, FALSE);
    RealizePalette(hdc);
    for (i = 0; i < _countof(form); i++)
    {
        HBRUSH hbr = CreateSolidBrush(form[i].color);
        HPEN hpen = CreatePen(PS_SOLID, 1, form[i].color);
        HGDIOBJ hbrOld = SelectObject(hdc, hbr), hpenOld = SelectObject(hdc, hpen);
        COLORREF brush, pen;

        PatBlt(hdc, 0, 0, W, H, WHITENESS);
        PatBlt(hdc, 6, 5, 34, 28, PATCOPY);
        brush = GetPixel(hdc, 20, 20);
        PatBlt(hdc, 0, 0, W, H, WHITENESS);
        MoveToEx(hdc, 6, 20, NULL);
        LineTo(hdc, 40, 20);
        pen = GetPixel(hdc, 20, 20);
        ok(brush == form[i].want, "Brush of 0x%08lx: 0x%06lx\n", form[i].color, brush);
        ok(pen == form[i].want, "Pen of 0x%08lx: 0x%06lx\n", form[i].color, pen);
        SelectObject(hdc, hbrOld);
        SelectObject(hdc, hpenOld);
        DeleteObject(hbr);
        DeleteObject(hpen);
    }
    SelectPalette(hdc, hpalOld, FALSE);
    SelectObject(hdc, hbmOld);
    DeleteObject(hpal);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

START_TEST(PaletteIndexBrush)
{
    struct { WORD version, count; PALETTEENTRY entry[4]; } pal =
        { 0x300, 4, { { 0, 0, 0, 0 }, { 0x21, 0x43, 0x65, 0 }, { 0x87, 0xA9, 0xCB, 0 }, { 0xFF, 0xFF, 0xFF, 0 } } };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0), hbmOld = SelectObject(hdc, hbm);
    HPALETTE hpal = CreatePalette((LOGPALETTE *)&pal), hpalOld = SelectPalette(hdc, hpal, FALSE);
    int brush, draw, i;

    ok(hbm != NULL && hpal != NULL, "No bitmap or palette\n");
    RealizePalette(hdc);
    SetBkColor(hdc, GAP);
    SetTextColor(hdc, INK);
    SetBkMode(hdc, OPAQUE);

    for (brush = 0; brush < BRUSH_COUNT; brush++)
    {
        COLORREF color = PALETTEINDEX(brush == HATCHED ? 2 : 1);
        COLORREF first = brush == HATCHED ? ENTRY2 : ENTRY1, second = brush == HATCHED ? GAP : ENTRY2;
        LOGBRUSH lb = { brush == HATCHED ? BS_HATCHED : BS_SOLID, color, HS_CROSS };
        HBRUSH hbr = brush == SOLID ? CreateSolidBrush(color) : brush == HATCHED ? CreateHatchBrush(HS_CROSS, color) :
                     CreatePaletteDibBrush();
        HPEN hpen = brush == DIB ? NULL : ExtCreatePen(PS_GEOMETRIC | PS_SOLID, 5, &lb, 0, NULL);

        ok(hbr != NULL, "No %s brush\n", g_brush[brush]);
        for (draw = 0; draw < (brush == DIB ? PEN_ELLIPSE : DRAW_COUNT); draw++)
        {
            int n1 = 0, n2 = 0, other = 0;
            COLORREF wrong = 0;

            PatBlt(hdc, 0, 0, W, H, WHITENESS);
            Draw(hdc, draw, hbr, hpen);
            for (i = 0; i < W * H; i++)
            {
                COLORREF c = GetPixel(hdc, i % W, i / W);

                if (c == first)
                    n1++;
                else if (c == second)
                    n2++;
                else if (c != PAPER)
                {
                    other++;
                    wrong = c;
                }
            }
            ok(n1 > 20, "%s, %s: %d pixels of the colour 0x%lx\n", g_brush[brush], g_draw[draw], n1, first);
            if (brush != SOLID)
                ok(n2 > 20, "%s, %s: %d pixels of the colour 0x%lx\n", g_brush[brush], g_draw[draw], n2, second);
            else
                ok(n2 == 0, "%s, %s: %d pixels of the colour 0x%lx\n", g_brush[brush], g_draw[draw], n2, second);
            ok(other == 0, "%s, %s: %d pixels of another colour, one is 0x%lx\n", g_brush[brush], g_draw[draw], other, wrong);
        }
        DeleteObject(hbr);
        DeleteObject(hpen);
    }

    SelectPalette(hdc, hpalOld, FALSE);
    SelectObject(hdc, hbmOld);
    DeleteObject(hpal);
    DeleteObject(hbm);
    DeleteDC(hdc);

    Test_OneBpp();
    Test_ColorForms();
}
