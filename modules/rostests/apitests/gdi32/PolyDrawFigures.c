/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     PolyDraw on a memory DC without an open path: calls with many elements, with lines that
 *              close their figure and with curves, draw their figures and succeed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SIZE 64
#define WHITE 0x00FFFFFF
#define BLACK 0x00000000

static HDC ghdc;
static PULONG gpulBits;

static ULONG Pixel(int x, int y)
{
    return gpulBits[y * SIZE + x] & 0x00FFFFFF;
}

static void Clear(void)
{
    PatBlt(ghdc, 0, 0, SIZE, SIZE, WHITENESS);
    MoveToEx(ghdc, 10, 10, NULL);
}

/* The square 10,10 - 50,10 - 50,50 - 10,50 was drawn and nothing outside of it */
#define ok_square(what) do { \
        ok(Pixel(30, 10) == BLACK, "%s: the top side is missing\n", what); \
        ok(Pixel(50, 30) == BLACK, "%s: the right side is missing\n", what); \
        ok(Pixel(30, 50) == BLACK, "%s: the bottom side is missing\n", what); \
        ok(Pixel(10, 30) == BLACK, "%s: the left side is missing\n", what); \
        ok(Pixel(30, 30) == WHITE, "%s: the middle is drawn on\n", what); \
        ok(Pixel(5, 5) == WHITE && Pixel(58, 58) == WHITE && Pixel(58, 5) == WHITE && Pixel(5, 58) == WHITE, \
           "%s: drawn outside the square\n", what); \
    } while (0)

static const POINT Corners[4] = { { 50, 10 }, { 50, 50 }, { 10, 50 }, { 10, 10 } };

/* Count lines along the square from the current position 10,10; EveryNth of them close the figure (0: none) */
static void TestLines(ULONG Count, ULONG EveryNth, BOOL MoveFirst)
{
    POINT *Points;
    BYTE *Types;
    ULONG i, First = MoveFirst ? 1 : 0;
    char What[64];
    BOOL Ret;

    Points = HeapAlloc(GetProcessHeap(), 0, (Count + First) * sizeof(POINT));
    Types = HeapAlloc(GetProcessHeap(), 0, Count + First);
    if (!Points || !Types)
    {
        skip("No memory for %lu points\n", Count);
        return;
    }

    if (MoveFirst)
    {
        Points[0].x = 10;
        Points[0].y = 10;
        Types[0] = PT_MOVETO;
    }
    for (i = 0; i < Count; i++)
    {
        Points[First + i] = Corners[i % 4];
        Types[First + i] = PT_LINETO;
        if (EveryNth && (i % EveryNth) == EveryNth - 1)
            Types[First + i] |= PT_CLOSEFIGURE;
    }

    sprintf(What, "%lu lines, closing every %lu%s", Count, EveryNth, MoveFirst ? ", after a move" : "");
    Clear();
    SetLastError(0xdeadbeef);
    Ret = PolyDraw(ghdc, Points, Types, Count + First);
    ok(Ret == TRUE, "%s: PolyDraw failed, error %lu\n", What, GetLastError());
    if (Count >= 4 && (EveryNth == 0 || EveryNth == 4))
    {
        /* Nothing closes, or the line back to the start does: the square */
        ok_square(What);
    }
    else if (Count >= 4)
    {
        /* Where the line after a closing one starts is not asserted here: the first side and the bounds are */
        ok(Pixel(30, 10) == BLACK, "%s: the top side is missing\n", What);
        ok(Pixel(5, 5) == WHITE && Pixel(58, 58) == WHITE && Pixel(58, 5) == WHITE && Pixel(5, 58) == WHITE,
           "%s: drawn outside the square\n", What);
    }

    HeapFree(GetProcessHeap(), 0, Points);
    HeapFree(GetProcessHeap(), 0, Types);
}

/* Groups of a closing line and a curve that closes: the curve runs along the top side of the square and back */
static void TestLinesAndCurves(ULONG Groups)
{
    static const POINT Group[4] = { { 50, 10 }, { 50, 50 }, { 10, 50 }, { 10, 10 } };
    POINT *Points;
    BYTE *Types;
    ULONG i;
    char What[64];
    BOOL Ret;

    Points = HeapAlloc(GetProcessHeap(), 0, Groups * 4 * sizeof(POINT));
    Types = HeapAlloc(GetProcessHeap(), 0, Groups * 4);
    if (!Points || !Types)
    {
        skip("No memory for %lu groups\n", Groups);
        return;
    }

    for (i = 0; i < Groups; i++)
    {
        /* A line to the top right corner that closes the figure back to 10,10 ... */
        Points[i * 4] = Group[0];
        Types[i * 4] = PT_LINETO | PT_CLOSEFIGURE;
        /* ... and a curve with its control points on the other corners, closed as well */
        Points[i * 4 + 1] = Group[0];
        Types[i * 4 + 1] = PT_BEZIERTO;
        Points[i * 4 + 2] = Group[1];
        Types[i * 4 + 2] = PT_BEZIERTO;
        Points[i * 4 + 3] = Group[2];
        Types[i * 4 + 3] = PT_BEZIERTO | PT_CLOSEFIGURE;
    }

    sprintf(What, "%lu groups of a line and a curve", Groups);
    Clear();
    SetLastError(0xdeadbeef);
    Ret = PolyDraw(ghdc, Points, Types, Groups * 4);
    ok(Ret == TRUE, "%s: PolyDraw failed, error %lu\n", What, GetLastError());
    ok(Pixel(30, 10) == BLACK, "%s: the top side is missing\n", What);
    ok(Pixel(5, 5) == WHITE && Pixel(58, 58) == WHITE && Pixel(58, 5) == WHITE && Pixel(5, 58) == WHITE,
       "%s: drawn outside the square\n", What);

    HeapFree(GetProcessHeap(), 0, Points);
    HeapFree(GetProcessHeap(), 0, Types);
}

static void TestRefusedTypes(void)
{
    static const POINT Points[3] = { { 50, 10 }, { 50, 50 }, { 10, 50 } };
    static const BYTE ShortCurve[2] = { PT_BEZIERTO, PT_BEZIERTO };
    static const BYTE Unknown[1] = { 0x40 };

    /* A call with an element that is no line, curve or move, or with a curve that is not whole, draws nothing */
    Clear();
    ok(PolyDraw(ghdc, Points, ShortCurve, 2) == FALSE, "A curve of two points is accepted\n");
    ok(PolyDraw(ghdc, Points, Unknown, 1) == FALSE, "An unknown type is accepted\n");
    ok(Pixel(30, 10) == WHITE && Pixel(50, 30) == WHITE, "A refused call drew\n");
}

START_TEST(PolyDrawFigures)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), SIZE, -SIZE, 1, 32, BI_RGB } };
    HBITMAP hbmp, hbmpOld;
    DWORD Start = GetTickCount();

    ghdc = CreateCompatibleDC(NULL);
    hbmp = CreateDIBSection(ghdc, &bmi, DIB_RGB_COLORS, (PVOID *)&gpulBits, NULL, 0);
    if (!ghdc || !hbmp || !gpulBits)
    {
        skip("No memory DC\n");
        return;
    }
    hbmpOld = SelectObject(ghdc, hbmp);
    SelectObject(ghdc, GetStockObject(BLACK_PEN));

    /* Few elements */
    TestLines(1, 1, FALSE);
    TestLines(4, 0, FALSE);
    TestLines(4, 1, FALSE);
    TestLines(4, 4, TRUE);

    /* Many elements, none, some and all of them closing their figure */
    TestLines(300, 1, FALSE);
    TestLines(301, 1, FALSE);
    TestLines(302, 1, FALSE);
    TestLines(1000, 0, FALSE);
    TestLines(1000, 4, TRUE);
    TestLines(4000, 1, FALSE);
    TestLines(4000, 1, TRUE);
    TestLines(20000, 1, FALSE);

    /* Lines and curves */
    TestLinesAndCurves(1);
    TestLinesAndCurves(100);
    TestLinesAndCurves(1500);

    TestRefusedTypes();

    ok(GetTickCount() - Start < 60000, "The test took %lu ms\n", GetTickCount() - Start);

    SelectObject(ghdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(ghdc);
}
