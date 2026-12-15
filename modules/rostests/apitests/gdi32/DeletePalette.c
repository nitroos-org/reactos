/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         DeleteObject of a palette that is, or was, selected into a DC (cells measured on Windows 10)
 */

#ifdef PROBE
#include <windows.h>
#include <stdio.h>
#define ok(c, ...) do { printf("%s %s: ", (c) ? "ok  " : "FAIL", #c); printf(__VA_ARGS__); } while (0)
#define START_TEST(n) int main(void)
#else
#include "precomp.h"
#endif

static HPALETTE
MakePal(void)
{
    struct { WORD v; WORD n; PALETTEENTRY e[4]; } lp = { 0x300, 4 };
    int i;
    for (i = 0; i < 4; i++) { lp.e[i].peRed = i * 60; lp.e[i].peGreen = 255 - i * 60; lp.e[i].peBlue = 7 * i; }
    return CreatePalette((LOGPALETTE*)&lp);
}

static void
Draw(HDC hdc)
{
    HBRUSH hbr = CreateSolidBrush(PALETTERGB(60, 195, 7));
    HGDIOBJ hOld = SelectObject(hdc, hbr);
    Rectangle(hdc, 0, 0, 10, 10);
    PatBlt(hdc, 0, 0, 5, 5, PATCOPY);
    SelectObject(hdc, hOld);
    DeleteObject(hbr);
    SetPixel(hdc, 1, 1, PALETTERGB(60, 195, 7));
    { RECT rc = {0, 0, 4, 4}; FillRect(hdc, &rc, GetStockObject(DC_BRUSH)); }
}

static void
Test_Drawing(HDC hdcScr)
{
    HDC hdc = CreateCompatibleDC(hdcScr), hdc2;
    HBITMAP hbm = CreateCompatibleBitmap(hdcScr, 16, 16);
    HPALETTE hpal, hq, hold;
    HBRUSH hbr;
    HPEN hpen;
    HGDIOBJ hOld;
    RECT rc;
    int saved;

    SelectObject(hdc, hbm);

    /* SaveDC, select, draw, RestoreDC: the restore deselects it */
    hpal = MakePal();
    saved = SaveDC(hdc);
    SelectPalette(hdc, hpal, FALSE);
    Draw(hdc);
    RestoreDC(hdc, saved);
    ok(DeleteObject(hpal) == TRUE, "select, draw, RestoreDC\n");

    /* A saved state holds the palette that was selected when it was saved */
    hpal = MakePal();
    hq = MakePal();
    hold = SelectPalette(hdc, hpal, FALSE);
    Draw(hdc);
    saved = SaveDC(hdc);
    SelectPalette(hdc, hq, FALSE);
    Draw(hdc);
    ok(DeleteObject(hpal) == FALSE, "held by the saved state\n");
    RestoreDC(hdc, saved);
    ok(DeleteObject(hq) == TRUE, "not selected after the restore\n");
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == TRUE, "deselected\n");

    /* Selected into two DCs */
    hdc2 = CreateCompatibleDC(hdcScr);
    hpal = MakePal();
    SelectPalette(hdc, hpal, FALSE);
    SelectPalette(hdc2, hpal, FALSE);
    Draw(hdc);
    Draw(hdc2);
    SelectPalette(hdc, GetStockObject(DEFAULT_PALETTE), FALSE);
    ok(DeleteObject(hpal) == FALSE, "still selected into the other DC\n");
    SelectPalette(hdc2, GetStockObject(DEFAULT_PALETTE), FALSE);
    ok(DeleteObject(hpal) == TRUE, "both deselected\n");
    DeleteDC(hdc2);

    /* The right pixels with every kind of brush, the pen and the text colors of a DC with a palette */
    hpal = MakePal();
    SelectPalette(hdc, hpal, FALSE);
    RealizePalette(hdc);
    SetDCBrushColor(hdc, PALETTERGB(60, 195, 7));
    SetRect(&rc, 0, 0, 8, 8);
    FillRect(hdc, &rc, GetStockObject(DC_BRUSH));
    ok(GetPixel(hdc, 1, 1) == 0x07c33c, "DC_BRUSH pixel %06lx\n", (unsigned long)GetPixel(hdc, 1, 1));
    hbr = CreateSolidBrush(RGB(10, 20, 30));
    hOld = SelectObject(hdc, hbr);
    Rectangle(hdc, 0, 0, 8, 8);
    ok(GetPixel(hdc, 3, 3) == 0x1e140a, "solid brush pixel %06lx\n", (unsigned long)GetPixel(hdc, 3, 3));
    SelectObject(hdc, hOld);
    DeleteObject(hbr);
    hpen = CreatePen(PS_SOLID, 1, RGB(200, 100, 50));
    hOld = SelectObject(hdc, hpen);
    MoveToEx(hdc, 0, 12, NULL);
    LineTo(hdc, 10, 12);
    ok(GetPixel(hdc, 2, 12) == 0x3264c8, "pen pixel %06lx\n", (unsigned long)GetPixel(hdc, 2, 12));
    SelectObject(hdc, hOld);
    DeleteObject(hpen);
    SetBkColor(hdc, RGB(1, 2, 3));
    SetTextColor(hdc, RGB(250, 240, 230));
    SetRect(&rc, 0, 13, 16, 16);
    ExtTextOutW(hdc, 0, 13, ETO_OPAQUE, &rc, L"", 0, NULL);
    ok(GetPixel(hdc, 2, 14) == 0x030201, "background pixel %06lx\n", (unsigned long)GetPixel(hdc, 2, 14));
    SelectPalette(hdc, GetStockObject(DEFAULT_PALETTE), FALSE);
    ok(DeleteObject(hpal) == TRUE, "after drawing with every brush\n");

    DeleteDC(hdc);
    DeleteObject(hbm);
}

START_TEST(DeletePalette)
{
    HDC hdcScr = GetDC(NULL), hdc;
    HBITMAP hbm;
    HPALETTE hpal, hold;
    int saved;

    hdc = CreateCompatibleDC(hdcScr);
    hbm = CreateCompatibleBitmap(hdcScr, 16, 16);
    SelectObject(hdc, hbm);

    /* not selected */
    hpal = MakePal();
    ok(DeleteObject(hpal) == TRUE, "unselected\n");

    /* select, deselect, delete */
    hpal = MakePal();
    hold = SelectPalette(hdc, hpal, FALSE);
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == TRUE, "select, deselect\n");

    /* select, draw, deselect, delete */
    hpal = MakePal();
    hold = SelectPalette(hdc, hpal, FALSE);
    Draw(hdc);
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == TRUE, "select, draw, deselect\n");

    /* delete while selected */
    hpal = MakePal();
    hold = SelectPalette(hdc, hpal, FALSE);
    ok(DeleteObject(hpal) == FALSE, "while selected\n");
    ok(GetObjectType(hpal) == OBJ_PAL, "still a palette\n");
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == TRUE, "deselect then delete\n");

    /* SaveDC keeps it */
    hpal = MakePal();
    hold = SelectPalette(hdc, hpal, FALSE);
    saved = SaveDC(hdc);
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == FALSE, "held by a saved state\n");
    RestoreDC(hdc, saved);
    SelectPalette(hdc, hold, FALSE);
    ok(DeleteObject(hpal) == TRUE, "after RestoreDC and deselect\n");

    /* select, draw, DeleteDC first */
    {
        HDC hdc2 = CreateCompatibleDC(hdcScr);
        hpal = MakePal();
        SelectPalette(hdc2, hpal, FALSE);
        Draw(hdc2);
        DeleteDC(hdc2);
        ok(DeleteObject(hpal) == TRUE, "DeleteDC first\n");
    }

    DeleteDC(hdc);
    DeleteObject(hbm);
    Test_Drawing(hdcScr);
    ReleaseDC(NULL, hdcScr);
}
