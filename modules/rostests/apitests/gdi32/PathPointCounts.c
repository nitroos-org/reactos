/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Point counts of curves and lines: a path takes whole curves only and stays usable,
 *              a path made of lines holds points the caller gave, lines and curves from the current
 *              position end at their last point, a rotated region has the rotated bounds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define SIZE 64

static HDC ghdc;

static const POINT Curve[7] = { { 5, 5 }, { 10, 20 }, { 20, 30 }, { 30, 5 }, { 40, 20 }, { 50, 30 }, { 60, 5 } };

/* PolyBezier into an open path: a start point and three points for every curve, or nothing is added */
static void TestCurveCountsInPath(void)
{
    static const INT Refused[] = { 2, 3, 5, 6 };
    POINT Points[64];
    BYTE Types[64];
    INT i, Count;
    BOOL Ret;

    MoveToEx(ghdc, 1, 1, NULL);
    ok(BeginPath(ghdc), "BeginPath failed\n");

    for (i = 0; i < (INT)ARRAYSIZE(Refused); i++)
    {
        Ret = PolyBezier(ghdc, Curve, Refused[i]);
        ok(Ret == FALSE, "PolyBezier with %d points into a path succeeds\n", Refused[i]);
    }

    Ret = PolyBezier(ghdc, Curve, 4);
    ok(Ret == TRUE, "PolyBezier with 4 points into a path fails\n");
    Ret = PolyBezier(ghdc, Curve, 7);
    ok(Ret == TRUE, "PolyBezier with 7 points into a path fails\n");

    for (i = 0; i < (INT)ARRAYSIZE(Refused); i++)
    {
        Ret = PolyBezier(ghdc, Curve, Refused[i]);
        ok(Ret == FALSE, "PolyBezier with %d points into a path with curves succeeds\n", Refused[i]);
    }

    ok(EndPath(ghdc), "EndPath failed\n");

    /* Only the two whole calls are in the path */
    Count = GetPath(ghdc, NULL, NULL, 0);
    ok(Count == 11, "The path has %d points\n", Count);
    if (Count == 11)
    {
        Count = GetPath(ghdc, Points, Types, ARRAYSIZE(Points));
        ok(Count == 11, "GetPath returns %d\n", Count);
        ok(Types[0] == PT_MOVETO && Types[4] == PT_MOVETO, "Start types 0x%x 0x%x\n", Types[0], Types[4]);
        for (i = 1; i < 11; i++)
        {
            if (i != 4)
                ok(Types[i] == PT_BEZIERTO, "Type %d is 0x%x\n", i, Types[i]);
        }
        ok(Points[3].x == Curve[3].x && Points[3].y == Curve[3].y, "End of the first curve %ld,%ld\n", Points[3].x, Points[3].y);
        ok(Points[10].x == Curve[6].x && Points[10].y == Curve[6].y, "End of the last curve %ld,%ld\n", Points[10].x, Points[10].y);
    }

    /* The path can be flattened and drawn */
    ok(FlattenPath(ghdc), "FlattenPath failed\n");
    Count = GetPath(ghdc, NULL, NULL, 0);
    ok(Count >= 4, "The flattened path has %d points\n", Count);
    ok(StrokePath(ghdc), "StrokePath failed\n");

    /* A path with curves is drawn without being flattened first, and widened */
    ok(BeginPath(ghdc), "BeginPath failed\n");
    ok(PolyBezier(ghdc, Curve, 7), "PolyBezier with 7 points into a path fails\n");
    ok(PolyBezier(ghdc, Curve, 3) == FALSE, "PolyBezier with 3 points into a path succeeds\n");
    ok(EndPath(ghdc), "EndPath failed\n");
    ok(StrokePath(ghdc), "StrokePath of curves failed\n");

    ok(BeginPath(ghdc), "BeginPath failed\n");
    ok(PolyBezier(ghdc, Curve, 4), "PolyBezier with 4 points into a path fails\n");
    ok(PolyBezier(ghdc, Curve, 2) == FALSE, "PolyBezier with 2 points into a path succeeds\n");
    ok(EndPath(ghdc), "EndPath failed\n");
    ok(FlattenPath(ghdc), "FlattenPath of one curve failed\n");
    Count = GetPath(ghdc, NULL, NULL, 0);
    ok(Count >= 2, "The flattened curve has %d points\n", Count);
    AbortPath(ghdc);
}

/* Is the point one of those the test gave? */
static BOOL IsGiven(const POINT *Point, const POINT *Given, INT GivenCount)
{
    INT i;

    for (i = 0; i < GivenCount; i++)
    {
        if (Point->x == Given[i].x && Point->y == Given[i].y)
            return TRUE;
    }
    return FALSE;
}

/* PolylineTo into an open path: the path holds the current position and points of the call, nothing else */
static void TestLinesInPath(void)
{
    /* The current position first, then the points of the two calls */
    static const POINT Given[] = { { 3, 4 }, { 10, 11 }, { 20, 12 }, { 30, 13 }, { 31, 40 }, { 32, 50 } };
    POINT Points[16];
    BYTE Types[16];
    INT i, Count;
    POINT Pos;

    /* One call: the current position and the three points */
    MoveToEx(ghdc, Given[0].x, Given[0].y, NULL);
    ok(BeginPath(ghdc), "BeginPath failed\n");
    ok(PolylineTo(ghdc, &Given[1], 3), "PolylineTo failed\n");
    ok(EndPath(ghdc), "EndPath failed\n");
    Count = GetPath(ghdc, Points, Types, ARRAYSIZE(Points));
    ok(Count == 4, "The path of one call has %d points\n", Count);
    if (Count == 4)
    {
        for (i = 0; i < 4; i++)
        {
            ok(Points[i].x == Given[i].x && Points[i].y == Given[i].y, "Point %d is %ld,%ld\n",
               i, Points[i].x, Points[i].y);
            ok(Types[i] == (i == 0 ? PT_MOVETO : PT_LINETO), "Type %d is 0x%x\n", i, Types[i]);
        }
    }
    AbortPath(ghdc);

    /* Two calls: the second goes on from the end of the first. Each call may put the position it starts
       from into the path again, so the path has at most seven entries */
    MoveToEx(ghdc, Given[0].x, Given[0].y, NULL);
    ok(BeginPath(ghdc), "BeginPath failed\n");
    ok(PolylineTo(ghdc, &Given[1], 3), "PolylineTo failed\n");
    ok(GetCurrentPositionEx(ghdc, &Pos), "GetCurrentPositionEx failed\n");
    ok(Pos.x == Given[3].x && Pos.y == Given[3].y, "Current position %ld,%ld\n", Pos.x, Pos.y);
    ok(PolylineTo(ghdc, &Given[4], 2), "Second PolylineTo failed\n");
    ok(GetCurrentPositionEx(ghdc, &Pos), "GetCurrentPositionEx failed\n");
    ok(Pos.x == Given[5].x && Pos.y == Given[5].y, "Current position %ld,%ld\n", Pos.x, Pos.y);
    ok(EndPath(ghdc), "EndPath failed\n");

    Count = GetPath(ghdc, NULL, NULL, 0);
    ok(Count >= 6 && Count <= 7, "The path has %d points\n", Count);
    if (Count >= 6 && Count <= 7)
    {
        Count = GetPath(ghdc, Points, Types, ARRAYSIZE(Points));
        ok(Count >= 6 && Count <= 7, "GetPath returns %d\n", Count);
        ok(Types[0] == PT_MOVETO, "First type 0x%x\n", Types[0]);
        for (i = 0; i < Count && i < (INT)ARRAYSIZE(Points); i++)
        {
            ok(IsGiven(&Points[i], Given, ARRAYSIZE(Given)), "Point %d (%ld,%ld) is none of the call's\n",
               i, Points[i].x, Points[i].y);
            if (i > 0)
                ok(Types[i] == PT_LINETO, "Type %d is 0x%x\n", i, Types[i]);
        }
        ok(Points[Count - 1].x == Given[5].x && Points[Count - 1].y == Given[5].y, "Last point %ld,%ld\n",
           Points[Count - 1].x, Points[Count - 1].y);
    }
    AbortPath(ghdc);
}

/* Without a path: lines and curves from the current position are drawn and end at their last point */
static void TestDrawnFromCurrentPosition(void)
{
    static const POINT Lines[3] = { { 20, 10 }, { 20, 30 }, { 40, 30 } };
    POINT Pos;

    PatBlt(ghdc, 0, 0, SIZE, SIZE, WHITENESS);
    ok(Polyline(ghdc, Lines, 3), "Polyline failed\n");
    ok(GetPixel(ghdc, 20, 20) == RGB(0, 0, 0), "Polyline: the line is missing\n");

    PatBlt(ghdc, 0, 0, SIZE, SIZE, WHITENESS);
    MoveToEx(ghdc, 10, 10, NULL);
    ok(PolylineTo(ghdc, Lines, 3), "PolylineTo failed\n");
    ok(GetPixel(ghdc, 15, 10) == RGB(0, 0, 0), "PolylineTo: the line from the current position is missing\n");
    ok(GetPixel(ghdc, 30, 30) == RGB(0, 0, 0), "PolylineTo: the last line is missing\n");
    ok(GetCurrentPositionEx(ghdc, &Pos), "GetCurrentPositionEx failed\n");
    ok(Pos.x == 40 && Pos.y == 30, "PolylineTo: current position %ld,%ld\n", Pos.x, Pos.y);

    MoveToEx(ghdc, 5, 5, NULL);
    ok(PolyBezierTo(ghdc, &Curve[1], 3), "PolyBezierTo failed\n");
    ok(GetCurrentPositionEx(ghdc, &Pos), "GetCurrentPositionEx failed\n");
    ok(Pos.x == Curve[3].x && Pos.y == Curve[3].y, "PolyBezierTo: current position %ld,%ld\n", Pos.x, Pos.y);
    ok(PolyBezierTo(ghdc, &Curve[1], 6), "PolyBezierTo with two curves failed\n");
    ok(GetCurrentPositionEx(ghdc, &Pos), "GetCurrentPositionEx failed\n");
    ok(Pos.x == Curve[6].x && Pos.y == Curve[6].y, "PolyBezierTo: current position %ld,%ld\n", Pos.x, Pos.y);
}

/* A region of a few rectangles turned by a quarter: x' = -y, y' = x */
static void TestRotatedRegion(void)
{
    static const XFORM Quarter = { 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f };
    struct
    {
        RGNDATAHEADER Header;
        RECT Rects[3];
    } Data;
    RECT Box;
    HRGN Region;
    INT Kind;

    Data.Header.dwSize = sizeof(Data.Header);
    Data.Header.iType = RDH_RECTANGLES;
    Data.Header.nCount = 3;
    Data.Header.nRgnSize = sizeof(Data.Rects);
    SetRect(&Data.Header.rcBound, 0, 0, 40, 100);
    SetRect(&Data.Rects[0], 0, 0, 40, 20);
    SetRect(&Data.Rects[1], 0, 40, 20, 60);
    SetRect(&Data.Rects[2], 10, 80, 40, 100);

    Region = ExtCreateRegion(&Quarter, sizeof(Data), (const RGNDATA *)&Data);
    ok(Region != NULL, "ExtCreateRegion with a rotation failed\n");
    if (!Region)
        return;

    Kind = GetRgnBox(Region, &Box);
    ok(Kind == COMPLEXREGION, "The rotated region is of kind %d\n", Kind);

    /* The bounds 0,0 - 40,100 turn into -100,0 - 0,40; the edge may fall on either side of a pixel */
    ok(Box.left >= -101 && Box.left <= -99, "left %ld\n", Box.left);
    ok(Box.top >= -1 && Box.top <= 1, "top %ld\n", Box.top);
    ok(Box.right >= -1 && Box.right <= 1, "right %ld\n", Box.right);
    ok(Box.bottom >= 39 && Box.bottom <= 41, "bottom %ld\n", Box.bottom);

    /* The middle rectangle 0,40 - 20,60 is at -60,0 - -40,20 */
    ok(PtInRegion(Region, -50, 10), "The middle rectangle is missing\n");
    ok(!PtInRegion(Region, -30, 10), "The gap between the rectangles is filled\n");
    ok(!PtInRegion(Region, -50, 30), "The space beside the middle rectangle is filled\n");

    DeleteObject(Region);
}

START_TEST(PathPointCounts)
{
    BITMAPINFO bmi;
    HBITMAP hbmp, hbmpOld;
    PVOID Bits;

    ghdc = CreateCompatibleDC(NULL);
    ok(ghdc != NULL, "No memory DC\n");
    if (!ghdc)
        return;

    RtlZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = SIZE;
    bmi.bmiHeader.biHeight = -SIZE;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    hbmp = CreateDIBSection(ghdc, &bmi, DIB_RGB_COLORS, &Bits, NULL, 0);
    ok(hbmp != NULL, "No bitmap\n");
    if (!hbmp)
    {
        DeleteDC(ghdc);
        return;
    }
    hbmpOld = SelectObject(ghdc, hbmp);
    PatBlt(ghdc, 0, 0, SIZE, SIZE, WHITENESS);

    TestCurveCountsInPath();
    TestLinesInPath();
    TestDrawnFromCurrentPosition();
    TestRotatedRegion();

    SelectObject(ghdc, hbmpOld);
    DeleteObject(hbmp);
    DeleteDC(ghdc);
}
