/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Arc(), ArcTo() and Chord() with start and end on one ray: the outline of the full ellipse, the pixels of Ellipse()
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected rows are measured values (box 100 x 80, white one pixel pen, black 32 bpp DIB of the size of the box, R2_COPYPEN,
 * both points (100, 40) of the box: 252 pixels, the same on 32 bit and 64 bit). A row is the list of the runs "first-end" of the
 * pixels that are set (end excluded). Measured on Windows (the box moved by 10, 10 in a larger bitmap) with the same 252 pixels:
 * Arc() with the start and the end on one ray from the centre (the points (80, 40), (65, 40), (190, 40) and the diagonal
 * (75, 60) -> (100, 80) for the end and the start (100, 40)), Chord() with the same point as start and end, and under R2_XORPEN
 * (once the 252 pixels, a second arc leaves none) and R2_NOT (252 pixels). Also measured: Chord() with two points on one ray (252 pixels,
 * the ellipse without a chord), ArcTo() from (20, 20) with the start (110, 50) as the end and with a second point on the ray (341 pixels:
 * the ellipse and 89 pixels of the line), and, in a mapping mode of 10 units to the pixel with the box (100, 100, 1100, 900) and the start
 * (1100, 500), an Arc() whose end differs by less than a pixel: 252 pixels for the ends (1104, 500) and (1096, 500), none for the
 * ends (1103, 496), (1097, 496) and (1100, 496); on the other side of the start (ends (1103, 504), (1097, 504), (1100, 504)) 251
 * pixels, the ellipse without the pixel before the start pixel (the pixel below it). Under AD_CLOCKWISE the same ends give: the
 * one pixel of the start for (1103, 504), (1097, 504), (1100, 504) and the 252 pixels for (1103, 496), (1097, 496), (1100, 496).
 * ArcTo() draws the line to the START point of the arc in both directions, and the current position afterwards is the pixel of
 * the end of the arc (the point where the ray through the end point leaves the ellipse through the pixel centres, rounded down:
 * (99, 39) for an end on the right, (49, 0) for an end at the top of this box), in both directions. AngleArc() with a sweep of
 * 0 draws the line from the current position to the start point only (80 pixels for the line from (20, 20) to (100, 50)).
 * The pixel rows of an ArcTo() with an ordinary pair of points (the quarter of the ellipse) differ from Windows by a few pixels
 * (160 and 298 pixels against 152 and 278 measured, the second one is the three-quarter arc): not asserted.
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

/* ArcTo() from (10, 10) to the start point (100, 40) of the box: the pixels of the line that the outline of the ellipse does not have,
   for the rows 10 to 39 (measured: 341 pixels, the 252 of the ellipse and these 89) */
static const char *const g_arctoline[] =
{
    "10-12",   /* row 10 */
    "12-15",   /* row 11 */
    "15-18",   /* row 12 */
    "18-21",   /* row 13 */
    "21-24",   /* row 14 */
    "24-27",   /* row 15 */
    "27-30",   /* row 16 */
    "30-33",   /* row 17 */
    "33-36",   /* row 18 */
    "36-39",   /* row 19 */
    "39-42",   /* row 20 */
    "42-45",   /* row 21 */
    "45-48",   /* row 22 */
    "48-51",   /* row 23 */
    "51-54",   /* row 24 */
    "54-57",   /* row 25 */
    "57-60",   /* row 26 */
    "60-63",   /* row 27 */
    "63-66",   /* row 28 */
    "66-69",   /* row 29 */
    "69-72",   /* row 30 */
    "72-75",   /* row 31 */
    "75-78",   /* row 32 */
    "78-81",   /* row 33 */
    "81-84",   /* row 34 */
    "84-87",   /* row 35 */
    "87-90",   /* row 36 */
    "90-93",   /* row 37 */
    "93-96",   /* row 38 */
    "96-99",   /* row 39 */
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
    int bad, first, ink, i;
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
    ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "XORPEN: the arc does not draw the pixels of the ellipse (%d pixels)\n", CountInk(bits));
    Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    ok(CountInk(bits) == 0, "XORPEN: a second arc leaves %d pixels\n", CountInk(bits));

    /* R2_NOT on a black bitmap: the pen colour does not matter, every pixel of the outline is inverted once. The high byte
       of a pixel, which BI_RGB does not use, is left out of the comparison */
    SetROP2(hdc, R2_NOT);
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    Arc(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2);
    GdiFlush();
    for (i = 0; i < BW * BH; i++)
        bits[i] &= 0xFFFFFF;
    ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "NOT: the arc does not draw the pixels of the ellipse (%d pixels)\n", CountInk(bits));

    /* Start and end on one ray from the centre (50, 40): the same outline, whatever the distance from the centre */
    SetROP2(hdc, R2_COPYPEN);
    for (i = 0; i < 4; i++)
    {
        static const int pts[4][4] = { {100, 40, 80, 40}, {100, 40, 65, 40}, {100, 40, 190, 40}, {75, 60, 100, 80} };

        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        ok(Arc(hdc, 0, 0, BW, BH, pts[i][0], pts[i][1], pts[i][2], pts[i][3]), "Arc failed\n");
        GdiFlush();
        ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "ray %d: %d pixels, not the outline of the ellipse (252)\n", i, CountInk(bits));
    }

    /* Chord() with one point as the start and the end */
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    ok(Chord(hdc, 0, 0, BW, BH, BW, BH / 2, BW, BH / 2), "Chord failed\n");
    GdiFlush();
    ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "Chord: %d pixels, not the outline of the ellipse (252)\n", CountInk(bits));

    /* Chord() with two points on one ray: the outline of the ellipse, no chord */
    ZeroMemory(bits, BW * BH * sizeof(DWORD));
    ok(Chord(hdc, 0, 0, BW, BH, BW, BH / 2, 65, BH / 2), "Chord failed\n");
    GdiFlush();
    ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "Chord on a ray: %d pixels, not the outline of the ellipse (252)\n", CountInk(bits));

    /* ArcTo() with one point and with two points on one ray: the outline of the ellipse and the line from the current position */
    for (i = 0; i < 2; i++)
    {
        DWORD *want = HeapAlloc(GetProcessHeap(), 0, BW * BH * sizeof(DWORD));
        int y;

        if (!want)
            break;
        memcpy(want, copy, BW * BH * sizeof(DWORD));
        for (y = 10; y < 40; y++)
        {
            const char *t = g_arctoline[y - 10];
            int first, end, x;

            if (sscanf(t, "%d-%d", &first, &end) == 2)
                for (x = first; x < end; x++)
                    want[y * BW + x] = 0xFFFFFF;
        }
        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        MoveToEx(hdc, 10, 10, NULL);
        ok(ArcTo(hdc, 0, 0, BW, BH, BW, BH / 2, i ? 65 : BW, BH / 2), "ArcTo failed\n");
        GdiFlush();
        ok(memcmp(bits, want, BW * BH * sizeof(DWORD)) == 0, "ArcTo %s: %d pixels, expected the ellipse and the line (341)\n",
           i ? "on a ray" : "same point", CountInk(bits));
        HeapFree(GetProcessHeap(), 0, want);
    }

    /* A mapping mode of 10 units to the pixel: start and end that are one device pixel, not the same point. An end on the ray
       of the start draws the outline, an end turned counter-clockwise from the start (above it, on the screen) an arc of
       less than a pixel: nothing. An end turned clockwise (below the start) draws the outline without the pixel before the
       start pixel (the pixel below it, (99, 40)) */
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 10, 10, NULL);
    SetViewportExtEx(hdc, 1, 1, NULL);
    for (i = 0; i < 8; i++)
    {
        static const int d[8][2] = { {4, 0}, {-4, 0}, {3, -4}, {-3, -4}, {0, -4}, {3, 4}, {-3, 4}, {0, 4} };

        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        ok(Arc(hdc, 0, 0, 10 * BW, 10 * BH, 10 * BW, 5 * BH, 10 * BW + d[i][0], 5 * BH + d[i][1]), "Arc failed\n");
        GdiFlush();
        if (i < 2)
            ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "mm end %d,%d: %d pixels, not the outline of the ellipse (252)\n",
               d[i][0], d[i][1], CountInk(bits));
        else if (i < 5)
            ok(CountInk(bits) == 0, "mm end %d,%d: %d pixels, expected none\n", d[i][0], d[i][1], CountInk(bits));
        else
        {
            DWORD *want = HeapAlloc(GetProcessHeap(), 0, BW * BH * sizeof(DWORD));

            if (want)
            {
                memcpy(want, copy, BW * BH * sizeof(DWORD));
                want[40 * BW + 99] = 0;
                ok(memcmp(bits, want, BW * BH * sizeof(DWORD)) == 0,
                   "mm end %d,%d: %d pixels, not the outline without the pixel before the start (251)\n",
                   d[i][0], d[i][1], CountInk(bits));
                HeapFree(GetProcessHeap(), 0, want);
            }
        }
    }

    /* Clockwise arc direction: an end turned counter-clockwise from the start (below it) is the arc of less than a pixel: the one
       pixel of the start; an end turned clockwise (above it) the sweep is almost full: the outline */
    SetArcDirection(hdc, AD_CLOCKWISE);
    for (i = 2; i < 8; i++)
    {
        static const int d[8][2] = { {4, 0}, {-4, 0}, {3, -4}, {-3, -4}, {0, -4}, {3, 4}, {-3, 4}, {0, 4} };

        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        ok(Arc(hdc, 0, 0, 10 * BW, 10 * BH, 10 * BW, 5 * BH, 10 * BW + d[i][0], 5 * BH + d[i][1]), "Arc failed\n");
        GdiFlush();
        if (i < 5)
            ok(memcmp(bits, copy, BW * BH * sizeof(DWORD)) == 0, "clockwise, mm end %d,%d: %d pixels, not the outline (252)\n",
               d[i][0], d[i][1], CountInk(bits));
        else
            ok(CountInk(bits) == 1 && (bits[39 * BW + 99] & 0xFFFFFF), "clockwise, mm end %d,%d: %d pixels, expected the pixel (99, 39)\n",
               d[i][0], d[i][1], CountInk(bits));
    }
    SetArcDirection(hdc, AD_COUNTERCLOCKWISE);
    SetMapMode(hdc, MM_TEXT);

    /* ArcTo() in both directions: the line goes to the start point, the position afterwards is the pixel of the end */
    for (i = 0; i < 6; i++)
    {
        static const struct { int pt[4]; BOOL cw; int cur[2]; BOOL pixels; } c[6] =
        {
            { {BW, BH / 2, BW, BH / 2}, FALSE, {99, 39}, TRUE },
            { {BW, BH / 2, 65, BH / 2}, FALSE, {99, 39}, TRUE },
            { {BW, BH / 2, BW, BH / 2}, TRUE, {99, 39}, TRUE },
            { {BW, BH / 2, 65, BH / 2}, TRUE, {99, 39}, TRUE },
            { {BW, BH / 2, 50, 0}, FALSE, {49, 0}, FALSE },
            { {BW, BH / 2, 50, 0}, TRUE, {49, 0}, FALSE },
        };
        POINT pos;

        ZeroMemory(bits, BW * BH * sizeof(DWORD));
        SetArcDirection(hdc, c[i].cw ? AD_CLOCKWISE : AD_COUNTERCLOCKWISE);
        MoveToEx(hdc, 10, 10, NULL);
        ok(ArcTo(hdc, 0, 0, BW, BH, c[i].pt[0], c[i].pt[1], c[i].pt[2], c[i].pt[3]), "ArcTo failed\n");
        GdiFlush();
        ok(GetCurrentPositionEx(hdc, &pos), "GetCurrentPositionEx failed\n");
        ok(pos.x == c[i].cur[0] && pos.y == c[i].cur[1], "ArcTo %d: the position is %ld,%ld, expected %d,%d\n", i,
           pos.x, pos.y, c[i].cur[0], c[i].cur[1]);
        if (c[i].pixels)
        {
            DWORD *want = HeapAlloc(GetProcessHeap(), 0, BW * BH * sizeof(DWORD));
            int y;

            if (want)
            {
                memcpy(want, copy, BW * BH * sizeof(DWORD));
                for (y = 10; y < 40; y++)
                {
                    int first, end, x;

                    if (sscanf(g_arctoline[y - 10], "%d-%d", &first, &end) == 2)
                        for (x = first; x < end; x++)
                            want[y * BW + x] = 0xFFFFFF;
                }
                ok(memcmp(bits, want, BW * BH * sizeof(DWORD)) == 0, "ArcTo %d: %d pixels, expected the ellipse and the line (341)\n",
                   i, CountInk(bits));
                HeapFree(GetProcessHeap(), 0, want);
            }
        }
    }
    SetArcDirection(hdc, AD_COUNTERCLOCKWISE);

    /* AngleArc() with a sweep of 0: only the line to the start point (the same 80 pixels as LineTo gives) */
    {
        DWORD *want = HeapAlloc(GetProcessHeap(), 0, BW * BH * sizeof(DWORD));
        POINT pos;

        if (want)
        {
            ZeroMemory(bits, BW * BH * sizeof(DWORD));
            MoveToEx(hdc, 20, 20, NULL);
            LineTo(hdc, 100, 50);
            GdiFlush();
            memcpy(want, bits, BW * BH * sizeof(DWORD));
            ok(CountInk(want) == 80, "the line has %d pixels, expected 80\n", CountInk(want));
            ZeroMemory(bits, BW * BH * sizeof(DWORD));
            MoveToEx(hdc, 20, 20, NULL);
            ok(AngleArc(hdc, 60, 50, 40, 0.0f, 0.0f), "AngleArc failed\n");
            GdiFlush();
            ok(memcmp(bits, want, BW * BH * sizeof(DWORD)) == 0, "AngleArc with a sweep of 0: %d pixels, expected the line (80)\n",
               CountInk(bits));
            GetCurrentPositionEx(hdc, &pos);
            ok(pos.x == 100 && pos.y == 50, "AngleArc with a sweep of 0: the position is %ld,%ld\n", pos.x, pos.y);
            HeapFree(GetProcessHeap(), 0, want);
        }
        MoveToEx(hdc, 20, 20, NULL);
        AngleArc(hdc, 60, 50, 40, 0.0f, 360.0f);
        GetCurrentPositionEx(hdc, &pos);
        ok(pos.x == 100 && pos.y == 50, "AngleArc 360: the position is %ld,%ld\n", pos.x, pos.y);
        MoveToEx(hdc, 20, 20, NULL);
        AngleArc(hdc, 60, 50, 40, 0.0f, 90.0f);
        GetCurrentPositionEx(hdc, &pos);
        ok(pos.x == 60 && pos.y == 10, "AngleArc 90: the position is %ld,%ld\n", pos.x, pos.y);
    }

    SetROP2(hdc, R2_COPYPEN);
    SelectObject(hdc, hbrOld);
    SelectObject(hdc, hpenOld);
    DeleteObject(hpen);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(hdc);
    HeapFree(GetProcessHeap(), 0, copy);
}
