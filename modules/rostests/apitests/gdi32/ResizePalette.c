/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:         ResizePalette: what it does to the entries, and what it refuses (cells measured on Windows 10)
 * COPYRIGHT:       Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SENTINEL 0xDEAD0001UL

static PALETTEENTRY
Entry(UINT i)
{
    static const BYTE flags[4] = { 0, PC_RESERVED, PC_EXPLICIT, PC_NOCOLLAPSE };
    PALETTEENTRY pe;

    pe.peRed = (BYTE)(10 + i);
    pe.peGreen = (BYTE)(100 + (i & 0x3f));
    pe.peBlue = (BYTE)(200 - (i & 0x3f));
    pe.peFlags = flags[i & 3];
    return pe;
}

static HPALETTE
MakePal(UINT n)
{
    LOGPALETTE *lp = malloc(FIELD_OFFSET(LOGPALETTE, palPalEntry[n]));
    HPALETTE hpal;
    UINT i;

    lp->palVersion = 0x300;
    lp->palNumEntries = (WORD)n;
    for (i = 0; i < n; i++)
        lp->palPalEntry[i] = Entry(i);
    hpal = CreatePalette(lp);
    free(lp);
    return hpal;
}

static UINT
Count(HPALETTE hpal)
{
    WORD cnt = 0xffff;

    ok_int(GetObjectW(hpal, sizeof(cnt), &cnt), sizeof(cnt));
    return cnt;
}

/*
 * The palette has "count" entries: the first "kept" are those MakePal made, the others are all zero (red, green,
 * blue and flags). A read of more entries than there are returns what there is.
 */
static void
CheckPal(const char *what, HPALETTE hpal, UINT count, UINT kept)
{
    PALETTEENTRY *pe = calloc(count + 4, sizeof(*pe));
    UINT i, got, bad = 0;

    ok(Count(hpal) == count, "%s: count %u, expected %u\n", what, Count(hpal), count);
    got = GetPaletteEntries(hpal, 0, count + 3, pe);
    ok(got == count, "%s: GetPaletteEntries returned %u, expected %u\n", what, got, count);
    for (i = 0; i < count && i < got; i++)
    {
        PALETTEENTRY ex;

        if (i < kept)
            ex = Entry(i);
        else
            ex.peRed = ex.peGreen = ex.peBlue = ex.peFlags = 0;
        if (pe[i].peRed != ex.peRed || pe[i].peGreen != ex.peGreen || pe[i].peBlue != ex.peBlue ||
            pe[i].peFlags != ex.peFlags)
        {
            if (!bad)
                trace("%s: entry %u is %u,%u,%u,%u, expected %u,%u,%u,%u\n", what, i, pe[i].peRed, pe[i].peGreen,
                      pe[i].peBlue, pe[i].peFlags, ex.peRed, ex.peGreen, ex.peBlue, ex.peFlags);
            bad++;
        }
    }
    ok(bad == 0, "%s: %u of %u entries have the wrong value\n", what, bad, count);
    ok(GetPaletteEntries(hpal, count, 4, pe) == 0, "%s: a read at the count returned entries\n", what);
    free(pe);
}

/* ResizePalette, and the last error is left alone whatever the result */
static BOOL
Resize(HPALETTE hpal, UINT n)
{
    BOOL ret;

    SetLastError(SENTINEL);
    ret = ResizePalette(hpal, n);
    ok(GetLastError() == SENTINEL, "ResizePalette(%u) changed the last error to %lu\n", n, GetLastError());
    return ret;
}

static void
Test_Sizes(void)
{
    HPALETTE hpal;
    BOOL ret;

    /* shrink */
    hpal = MakePal(8);
    ok(hpal != NULL, "CreatePalette failed\n");
    CheckPal("created 8", hpal, 8, 8);
    ret = Resize(hpal, 4);
    ok(ret == TRUE, "shrink: %d\n", ret);
    CheckPal("shrunk to 4", hpal, 4, 4);
    DeleteObject(hpal);

    /* grow: the new entries are black with flags 0 */
    hpal = MakePal(4);
    ret = Resize(hpal, 8);
    ok(ret == TRUE, "grow: %d\n", ret);
    CheckPal("grown to 8", hpal, 8, 4);
    DeleteObject(hpal);

    /* the same size */
    hpal = MakePal(4);
    ret = Resize(hpal, 4);
    ok(ret == TRUE, "same size: %d\n", ret);
    CheckPal("same size", hpal, 4, 4);
    DeleteObject(hpal);

    /* 0 is refused and changes nothing; 1 is accepted */
    hpal = MakePal(4);
    ret = Resize(hpal, 0);
    ok(ret == FALSE, "to 0 entries: %d\n", ret);
    CheckPal("after 0", hpal, 4, 4);
    ret = Resize(hpal, 1);
    ok(ret == TRUE, "to 1 entry: %d\n", ret);
    CheckPal("shrunk to 1", hpal, 1, 1);
    DeleteObject(hpal);

    /* 1024 is the most, 1025 and 0x10000 are refused and change nothing */
    hpal = MakePal(4);
    ret = Resize(hpal, 1025);
    ok(ret == FALSE, "to 1025 entries: %d\n", ret);
    CheckPal("after 1025", hpal, 4, 4);
    ret = Resize(hpal, 0x10000);
    ok(ret == FALSE, "to 0x10000 entries: %d\n", ret);
    CheckPal("after 0x10000", hpal, 4, 4);
    ret = Resize(hpal, 1024);
    ok(ret == TRUE, "to 1024 entries: %d\n", ret);
    CheckPal("grown to 1024", hpal, 1024, 4);
    DeleteObject(hpal);

    /* the entries that a shrink cut off are gone, not kept for a later grow */
    hpal = MakePal(8);
    ret = Resize(hpal, 2);
    ok(ret == TRUE, "8 to 2: %d\n", ret);
    ret = Resize(hpal, 8);
    ok(ret == TRUE, "2 to 8: %d\n", ret);
    CheckPal("8 -> 2 -> 8", hpal, 8, 2);
    DeleteObject(hpal);

    /* a refused 0 leaves the palette usable */
    hpal = MakePal(4);
    ret = Resize(hpal, 0);
    ok(ret == FALSE, "to 0 entries: %d\n", ret);
    ret = Resize(hpal, 4);
    ok(ret == TRUE, "4 to 4 after the refusal: %d\n", ret);
    CheckPal("after the refusal", hpal, 4, 4);
    DeleteObject(hpal);
}

static void
Test_Refused(void)
{
    HPALETTE hpal, hstock, hpal2, hht;
    HBITMAP hbmp;
    HPEN hpen;
    HBRUSH hbr;
    HDC hdc, hdc2;
    WORD cnt;
    BOOL ret;

    /* the stock palette is refused, also at its own size, and stays as it is */
    hstock = GetStockObject(DEFAULT_PALETTE);
    cnt = (WORD)Count(hstock);
    ret = Resize(hstock, cnt);
    ok(ret == FALSE, "stock palette at its own size: %d\n", ret);
    ok(Count(hstock) == cnt, "the stock palette has %u entries, had %u\n", Count(hstock), cnt);

    /* handles that are not a palette of the program */
    ret = Resize(NULL, 4);
    ok(ret == FALSE, "NULL: %d\n", ret);
    ret = Resize((HPALETTE)(LONG_PTR)-1, 4);
    ok(ret == FALSE, "-1: %d\n", ret);
    hpal = MakePal(4);
    DeleteObject(hpal);
    ret = Resize(hpal, 8);
    ok(ret == FALSE, "deleted palette: %d\n", ret);

    hbmp = CreateBitmap(8, 8, 1, 1, NULL);
    ret = Resize((HPALETTE)hbmp, 4);
    ok(ret == FALSE, "bitmap: %d\n", ret);
    ok(GetObjectType(hbmp) == OBJ_BITMAP, "the bitmap changed type\n");
    hpen = CreatePen(PS_SOLID, 1, RGB(1, 2, 3));
    ret = Resize((HPALETTE)hpen, 4);
    ok(ret == FALSE, "pen: %d\n", ret);
    ok(GetObjectType(hpen) == OBJ_PEN, "the pen changed type\n");
    hbr = CreateSolidBrush(RGB(1, 2, 3));
    ret = Resize((HPALETTE)hbr, 4);
    ok(ret == FALSE, "brush: %d\n", ret);
    ok(GetObjectType(hbr) == OBJ_BRUSH, "the brush changed type\n");
    hdc = CreateCompatibleDC(NULL);
    ret = Resize((HPALETTE)hdc, 4);
    ok(ret == FALSE, "memory DC: %d\n", ret);
    ok(GetObjectType(hdc) == OBJ_MEMDC, "the DC changed type\n");

    /*
     * The halftone palette of the screen is not one that CreatePalette made: no Windows answer is known for it, and
     * it keeps the answer it always had here (refused, unchanged), at its own size and at others.
     */
    hdc2 = GetDC(NULL);
    hht = CreateHalftonePalette(hdc2);
    ReleaseDC(NULL, hdc2);
    if (hht)
    {
        cnt = (WORD)Count(hht);
        ok(Resize(hht, cnt) == FALSE, "halftone palette at its own size\n");
        ok(Resize(hht, 8) == FALSE, "halftone palette to 8\n");
        ok(Resize(hht, 300) == FALSE, "halftone palette to 300\n");
        ok(Count(hht) == cnt, "the halftone palette has %u entries, had %u\n", Count(hht), cnt);
        DeleteObject(hht);
    }

    /* a palette still works after all that */
    hpal2 = MakePal(3);
    ret = Resize(hpal2, 5);
    ok(ret == TRUE, "a palette after the refusals: %d\n", ret);
    CheckPal("after the refusals", hpal2, 5, 3);
    DeleteObject(hpal2);

    DeleteDC(hdc);
    DeleteObject(hbmp);
    DeleteObject(hpen);
    DeleteObject(hbr);
}

/* A palette that is selected into a memory DC is resized, and stays selected */
static void
Test_Selected(void)
{
    HDC hdc = CreateCompatibleDC(NULL);
    HPALETTE hpal = MakePal(6), hold, hret;
    BOOL ret;

    hold = SelectPalette(hdc, hpal, FALSE);
    ok(hold != NULL, "SelectPalette failed\n");

    ret = Resize(hpal, 2);
    ok(ret == TRUE, "shrink while selected: %d\n", ret);
    CheckPal("shrunk, selected", hpal, 2, 2);
    hret = SelectPalette(hdc, hpal, FALSE);
    ok(hret == hpal, "the palette is not selected any more after the shrink: %p\n", hret);

    ret = Resize(hpal, 9);
    ok(ret == TRUE, "grow while selected: %d\n", ret);
    CheckPal("grown, selected", hpal, 9, 2);

    ret = Resize(hpal, 0);
    ok(ret == FALSE, "to 0 while selected: %d\n", ret);
    CheckPal("zero refused, selected", hpal, 9, 2);

    ret = Resize(hpal, 4);
    ok(ret == TRUE, "to 4 while selected: %d\n", ret);
    CheckPal("to 4, selected", hpal, 4, 2);
    hret = SelectPalette(hdc, hold, FALSE);
    ok(hret == hpal, "the palette was not the selected one: %p\n", hret);

    ret = Resize(hpal, 3);
    ok(ret == TRUE, "after it was deselected: %d\n", ret);
    CheckPal("deselected", hpal, 3, 2);

    DeleteObject(hpal);
    DeleteDC(hdc);
}

START_TEST(ResizePalette)
{
    Test_Sizes();
    Test_Refused();
    Test_Selected();
}
