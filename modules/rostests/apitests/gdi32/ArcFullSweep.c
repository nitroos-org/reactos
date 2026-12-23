/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Arc() with the same point as start and end: the outline of the full ellipse, the pixels of Ellipse()
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected rows are measured values (box 100 x 80, white one pixel pen, black 32 bpp DIB of the size of the box, R2_COPYPEN,
 * both points (100, 40) of the box: 252 pixels, the same on 32 bit and 64 bit). A row is the list of the runs "first-end" of the
 * pixels that are set (end excluded). The R2_XORPEN and R2_NOT cases are traces only: they compare the arc with the Ellipse() of
 * the same box, which is not a measured value (every pixel is drawn once, so the second arc of the XOR case restores the bitmap).
 */

#include "precomp.h"

#define BW 100
#define BH 80

static const char *const g_arcn[] =
{
    "44-56",
    "37-44 56-63",
    "33-37 63-67",
    "30-33 67-70",
    "28-30 70-72",
    "25-28 72-75",
    "23-25 75-77",
    "21-23 77-79",
    "20-21 79-80",
    "18-20 80-82",
    "17-18 82-83",
    "15-17 83-85",
    "14-15 85-86",
    "13-14 86-87",
    "12-13 87-88",
    "11-12 88-89",
    "10-11 89-90",
    "9-10 90-91",
    "8-9 91-92",
    "7-8 92-93",
    "7-8 92-93",
    "6-7 93-94",
    "5-6 94-95",
    "5-6 94-95",
    "4-5 95-96",
    "4-5 95-96",
    "3-4 96-97",
    "3-4 96-97",
    "2-3 97-98",
    "2-3 97-98",
    "2-3 97-98",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "0-1 99-100",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "1-2 98-99",
    "2-3 97-98",
    "2-3 97-98",
    "2-3 97-98",
    "3-4 96-97",
    "3-4 96-97",
    "4-5 95-96",
    "4-5 95-96",
    "5-6 94-95",
    "5-6 94-95",
    "6-7 93-94",
    "7-8 92-93",
    "7-8 92-93",
    "8-9 91-92",
    "9-10 90-91",
    "10-11 89-90",
    "11-12 88-89",
    "12-13 87-88",
    "13-14 86-87",
    "14-15 85-86",
    "15-17 83-85",
    "17-18 82-83",
    "18-20 80-82",
    "20-21 79-80",
    "21-23 77-79",
    "23-25 75-77",
    "25-28 72-75",
    "28-30 70-72",
    "30-33 67-70",
    "33-37 63-67",
    "37-44 56-63",
    "44-56",
};

/* Does the row y of the bitmap (bits, w pixels wide) hold exactly the runs of the text? */
static BOOL RowMatches(const DWORD *row, int w, const char *text)
{
    int x = 0, first, end, n;

    while (*text)
    {
        if (sscanf(text, "%d-%d%n", &first, &end, &n) != 2)
            return FALSE;
        for (; x < first; x++)
            if (row[x]) return FALSE;
        for (; x < end; x++)
            if (!row[x]) return FALSE;
        text += n;
        while (*text == ' ') text++;
    }
    for (; x < w; x++)
        if (row[x]) return FALSE;
    return TRUE;
}

static int CountInk(const DWORD *bits)
{
    int i, ink = 0;

    for (i = 0; i < BW * BH; i++)
        if (bits[i] & 0xFFFFFF) ink++;
    return ink;
}

static int BadRows(const DWORD *bits, int *first)
{
    int y, bad = 0;

    *first = -1;
    for (y = 0; y < BH; y++)
    {
        if (!RowMatches(bits + y * BW, BW, g_arcn[y]))
        {
            if (!bad) *first = y;
            bad++;
        }
    }
    return bad;
}

START_TEST(ArcFullSweep)
{
    BITMAPINFO bmi;
    DWORD *bits = NULL, *copy;
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HPEN hpen, hpenOld;
    HGDIOBJ hbrOld;
    int bad, first, ink;
    BOOL ret;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = BW;
    bmi.bmiHeader.biHeight = -BH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    copy = HeapAlloc(GetProcessHeap(), 0, BW * BH * sizeof(DWORD));
    if (!hdc || !hbmp || !bits || !copy)
    {
        skip("no bitmap\n");
        if (copy) HeapFree(GetProcessHeap(), 0, copy);
        if (hbmp) DeleteObject(hbmp);
        if (hdc) DeleteDC(hdc);
        return;
    }
    hbmpOld = SelectObject(hdc, hbmp);
    hpen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    hpenOld = SelectObject(hdc, hpen);
    hbrOld = SelectObject(hdc, GetStockObject(NULL_BRUSH));

    /* R2_COPYPEN: the measured rows */
    SetROP2(hdc, R2_COPYPEN);
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    ret = Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    ok(ret, "Arc failed\n");
    ink = CountInk(bits);
    bad = BadRows(bits, &first);
    ok(bad == 0, "COPYPEN: %d rows differ, the first is row %d\n", bad, first);
    ok(ink == 252, "COPYPEN: %d pixels, expected 252\n", ink);
    memcpy(copy, bits, BW * BH * sizeof(DWORD));

    /* the same pixels as Ellipse() */
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    ret = Ellipse(hdc, 0, 0, BW, BH);
    GdiFlush();
    ok(ret, "Ellipse failed\n");
    ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "COPYPEN: Arc and Ellipse draw different pixels\n");

    /* R2_XORPEN: once like the ellipse, twice back to black */
    SetROP2(hdc, R2_XORPEN);
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    trace("XORPEN: the arc %s the pixels of the ellipse (%d pixels)\n", memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0 ? "draws" : "does not draw", CountInk(bits));
    Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    trace("XORPEN: a second arc leaves %d pixels\n", CountInk(bits));

    /* R2_NOT on a black bitmap: the pen colour does not matter, every pixel of the outline is inverted once */
    SetROP2(hdc, R2_NOT);
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    trace("NOT: the arc %s the pixels of the ellipse (%d pixels)\n", memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0 ? "draws" : "does not draw", CountInk(bits));

    SetROP2(hdc, R2_COPYPEN);
    SelectObject(hdc, hbrOld);
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
    HeapFree(GetProcessHeap(), 0, copy);
}
