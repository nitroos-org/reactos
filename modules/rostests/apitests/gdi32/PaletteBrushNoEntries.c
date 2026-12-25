/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A brush of palette indices can be used whatever number of entries the palette of the DC was asked to have
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The answers of CreatePalette and ResizePalette for zero entries are not checked, only that the brush is usable afterwards.
 */

#include "precomp.h"

static HBRUSH CreateIndexBrush(void)
{
    struct { BITMAPINFOHEADER bih; WORD index[2]; DWORD bits[8]; } dib =
        { { sizeof(BITMAPINFOHEADER), 8, 8, 1, 1, BI_RGB }, { 0, 1 },
          { 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA } };

    return CreateDIBPatternBrushPt(&dib, DIB_PAL_COLORS);
}

START_TEST(PaletteBrushNoEntries)
{
    static const int depths[] = { 1, 4, 8, 32 };
    struct { WORD version, count; PALETTEENTRY entry[2]; } log = { 0x300, 2, { { 255, 0, 0, 0 }, { 0, 0, 255, 0 } } };
    unsigned int d, kind;

    for (d = 0; d < _countof(depths); d++)
    {
        struct { BITMAPINFOHEADER bih; RGBQUAD color[256]; } bmi =
            { { sizeof(BITMAPINFOHEADER), 32, -32, 1, depths[d], BI_RGB }, { { 0, 0, 0 }, { 255, 255, 255 } } };
        void *bits;
        HDC hdc = CreateCompatibleDC(NULL);
        HBITMAP hbm = CreateDIBSection(NULL, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        HGDIOBJ hbmOld = SelectObject(hdc, hbm);

        ok(hbm != NULL, "%d bpp: no bitmap\n", depths[d]);
        for (kind = 0; kind < 3; kind++)
        {
            HBRUSH hbr = CreateIndexBrush();
            HGDIOBJ hbrOld = SelectObject(hdc, hbr);
            HPALETTE hpal, hpalOld = NULL;

            ok(hbr != NULL, "%d bpp: no brush\n", depths[d]);
            log.count = kind == 0 ? 0 : 2;
            hpal = CreatePalette((LOGPALETTE *)&log);
            if (hpal)
                hpalOld = SelectPalette(hdc, hpal, FALSE);
            if (hpal && kind == 1)
                ResizePalette(hpal, 0);
            RealizePalette(hdc);
            PatBlt(hdc, 0, 0, 32, 32, PATCOPY);
            Rectangle(hdc, 2, 2, 30, 30);
            GdiFlush();

            /* With the default palette the brush draws */
            if (hpalOld)
                SelectPalette(hdc, hpalOld, FALSE);
            ok(PatBlt(hdc, 0, 0, 32, 32, PATCOPY), "%d bpp, palette %u: PatBlt failed\n", depths[d], kind);

            SelectObject(hdc, hbrOld);
            DeleteObject(hbr);
            if (hpal)
                DeleteObject(hpal);
        }
        SelectObject(hdc, hbmOld);
        DeleteObject(hbm);
        DeleteDC(hdc);
    }
}
