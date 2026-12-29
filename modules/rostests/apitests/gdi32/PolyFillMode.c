/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test which parts of self-crossing and overlapping figures the two polygon fill modes fill
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: the numbers of pixels, the pictures (Hash) and the modes, for every way of drawing, the
 * figures that reach far beyond the surface, and the turned and slanted ones. Not measured: the time that a far
 * figure takes, and the figures with many edges, whose picture follows from the fill rule.
 */

#include "precomp.h"

#define EDGE 40

static HDC hdc;
static DWORD *bits;

typedef struct
{
    const char *Name;
    int Counts[2];
    int Polygons;
    int Pixels[2]; /* ALTERNATE, WINDING */
    int PixelsWithPen[2];
    ULONG Hash[2];
    ULONG HashWithPen[2];
    POINT Points[12];
} FIGURE;

/* The order of the points matters: it is the direction of the outline */
static const FIGURE Figures[] =
{
    { "star", { 5 }, 1, { 278, 403 }, { 350, 452 }, { 0xc7603087, 0xddbec7c4 },
      { 0xf099c531, 0x3a696c75 },
      { { 20, 2 }, { 31, 35 }, { 2, 14 }, { 38, 14 }, { 9, 35 } } },
    { "two squares, same direction", { 4, 4 }, 2, { 680, 824 }, { 768, 889 }, { 0xeef44eed, 0x9f86167d },
      { 0xdeef7e1d, 0x2565f1f4 },
      { { 4, 4 }, { 26, 4 }, { 26, 26 }, { 4, 26 }, { 14, 14 }, { 36, 14 }, { 36, 36 }, { 14, 36 } } },
    { "two squares, opposite direction", { 4, 4 }, 2, { 680, 680 }, { 768, 768 }, { 0xeef44eed, 0xeef44eed },
      { 0xdeef7e1d, 0xdeef7e1d },
      { { 4, 4 }, { 26, 4 }, { 26, 26 }, { 4, 26 }, { 14, 14 }, { 14, 36 }, { 36, 36 }, { 36, 14 } } },
    { "square in a square, same direction", { 4, 4 }, 2, { 880, 1024 }, { 968, 1089 }, { 0xb4fe1f35, 0x658fe6c5 },
      { 0x19f7c19d, 0x19b81cf4 },
      { { 4, 4 }, { 36, 4 }, { 36, 36 }, { 4, 36 }, { 14, 14 }, { 26, 14 }, { 26, 26 }, { 14, 26 } } },
    { "square in a square, opposite direction", { 4, 4 }, 2, { 880, 880 }, { 968, 968 }, { 0xb4fe1f35, 0xb4fe1f35 },
      { 0x19f7c19d, 0x19f7c19d },
      { { 4, 4 }, { 36, 4 }, { 36, 36 }, { 4, 36 }, { 14, 14 }, { 14, 26 }, { 26, 26 }, { 26, 14 } } },
    { "one outline that runs around twice", { 8 }, 1, { 652, 976 }, { 752, 1041 }, { 0xe23db6c1, 0x42bd21d5 },
      { 0x17a5fb17, 0x0034bff4 },
      { { 4, 4 }, { 36, 4 }, { 36, 36 }, { 10, 36 }, { 10, 10 }, { 28, 10 }, { 28, 28 }, { 4, 28 } } },
};

static const char *const Ways[] =
{
    "PolyPolygon", "FillPath", "StrokeAndFillPath", "PathToRegion", "SelectClipPath", "PolyPolygon with a pen",
    "metafile", "enhanced metafile", "origin", "clip region", "CreatePolyPolygonRgn"
};

static int Filled(void)
{
    int i, n = 0;

    GdiFlush();
    for (i = 0; i < EDGE * EDGE; i++) n += (bits[i] & 0xffffff) != 0;
    return n;
}

/* FNV-1a of the picture, a byte for each pixel: 1 if it is filled */
static ULONG Hash(void)
{
    ULONG hash = 0x811c9dc5;
    int i;

    GdiFlush();
    for (i = 0; i < EDGE * EDGE; i++) hash = (hash ^ ((bits[i] & 0xffffff) != 0)) * 0x01000193;
    return hash;
}

static BOOL Middle(void)
{
    GdiFlush();
    return (bits[(EDGE / 2) * EDGE + EDGE / 2] & 0xffffff) != 0;
}

static BOOL Outline(HDC to, const FIGURE *f)
{
    return PolyPolygon(to, f->Points, f->Counts, f->Polygons);
}

static BOOL Path(const FIGURE *f)
{
    return BeginPath(hdc) && Outline(hdc, f) && EndPath(hdc);
}

static BOOL Draw(int way, const FIGURE *f, int mode)
{
    BOOL drawn = FALSE;
    HRGN region;

    switch (way)
    {
        case 0:
            return Outline(hdc, f);
        case 1:
            return Path(f) && FillPath(hdc);
        case 2:
            return Path(f) && StrokeAndFillPath(hdc);
        case 3:
            region = Path(f) ? PathToRegion(hdc) : NULL;
            drawn = region && PaintRgn(hdc, region);
            if (region) DeleteObject(region);
            return drawn;
        case 4:
            drawn = Path(f) && SelectClipPath(hdc, RGN_COPY);
            return PatBlt(hdc, 0, 0, EDGE, EDGE, WHITENESS) && drawn;
        case 5:
            SelectObject(hdc, GetStockObject(WHITE_PEN));
            return Outline(hdc, f);
        case 6:
        {
            /* The mode is recorded, the target has the other one */
            HDC record = CreateMetaFileA(NULL);
            HMETAFILE file;

            SetPolyFillMode(record, mode);
            Outline(record, f);
            file = CloseMetaFile(record);
            SetPolyFillMode(hdc, mode == WINDING ? ALTERNATE : WINDING);
            drawn = PlayMetaFile(hdc, file);
            DeleteMetaFile(file);
            return drawn;
        }
        case 7:
        {
            HDC record = CreateEnhMetaFileA(hdc, NULL, NULL, NULL);
            ENHMETAHEADER header;
            HENHMETAFILE file;
            RECT bounds;

            SetPolyFillMode(record, mode);
            SelectObject(record, GetStockObject(WHITE_BRUSH));
            SelectObject(record, GetStockObject(NULL_PEN));
            Outline(record, f);
            file = CloseEnhMetaFile(record);
            GetEnhMetaFileHeader(file, sizeof(header), &header);
            SetRect(&bounds, header.rclBounds.left, header.rclBounds.top, header.rclBounds.right, header.rclBounds.bottom);
            SetPolyFillMode(hdc, mode == WINDING ? ALTERNATE : WINDING);
            drawn = PlayEnhMetaFile(hdc, file, &bounds);
            DeleteEnhMetaFile(file);
            return drawn;
        }
        case 8:
        {
            /* The same pixels through an origin far away */
            FIGURE moved = *f;
            int i;

            for (i = 0; i < 12; i++)
            {
                moved.Points[i].x += 100000;
                moved.Points[i].y -= 100000;
            }
            SetWindowOrgEx(hdc, 100000, -100000, NULL);
            return Outline(hdc, &moved);
        }
        case 9:
        {
            /* Two halves, one after the other */
            region = CreateRectRgn(0, 0, 17, EDGE);
            SelectClipRgn(hdc, region);
            drawn = Outline(hdc, f);
            SetRectRgn(region, 17, 0, EDGE, EDGE);
            SelectClipRgn(hdc, region);
            DeleteObject(region);
            return Outline(hdc, f) && drawn;
        }
        case 10:
            region = CreatePolyPolygonRgn(f->Points, f->Counts, f->Polygons, mode);
            drawn = region && PaintRgn(hdc, region);
            if (region) DeleteObject(region);
            return drawn;
    }
    return FALSE;
}

static void Test_Figures(void)
{
    int figure, way, mode, saved, expected, after;
    ULONG hash;
    BOOL drawn;

    for (figure = 0; figure < ARRAYSIZE(Figures); figure++)
    {
        const FIGURE *f = &Figures[figure];

        for (mode = ALTERNATE; mode <= WINDING; mode++)
        {
            for (way = 0; way < ARRAYSIZE(Ways); way++)
            {
                saved = SaveDC(hdc);
                PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
                SetPolyFillMode(hdc, mode);
                drawn = Draw(way, f, mode);
                after = GetPolyFillMode(hdc);
                RestoreDC(hdc, saved);
                expected = way == 5 ? f->PixelsWithPen[mode - ALTERNATE] : f->Pixels[mode - ALTERNATE];
                ok(drawn, "%s, mode %d, %s failed\n", f->Name, mode, Ways[way]);
                ok(Filled() == expected, "%s, mode %d, %s: %d pixels, expected %d\n", f->Name, mode, Ways[way], Filled(), expected);
                hash = way == 5 ? f->HashWithPen[mode - ALTERNATE] : f->Hash[mode - ALTERNATE];
                ok(Hash() == hash, "%s, mode %d, %s: another picture, 0x%08lx\n", f->Name, mode, Ways[way], Hash());
                /* The old metafile sets the mode of the target, the enhanced one puts it back */
                expected = way == 7 ? (mode == WINDING ? ALTERNATE : WINDING) : mode;
                ok(after == expected, "%s, mode %d, %s: the mode is %d\n", f->Name, mode, Ways[way], after);
            }
        }
    }
}

static void Test_Modes(void)
{
    static const struct { int Mode; BOOL Middle; } modes[] =
    {
        { WINDING, TRUE }, { ALTERNATE, FALSE }, { 0, FALSE }, { 3, FALSE }, { -1, FALSE }, { 258, FALSE }, { WINDING, TRUE }
    };
    int i, saved, old = ALTERNATE, ret;

    ok(GetPolyFillMode(hdc) == ALTERNATE, "A new DC has mode %d\n", GetPolyFillMode(hdc));
    for (i = 0; i < ARRAYSIZE(modes); i++)
    {
        ret = SetPolyFillMode(hdc, modes[i].Mode);
        ok(ret == old, "%d: returned %d, expected %d\n", modes[i].Mode, ret, old);
        old = modes[i].Mode;
        ok(GetPolyFillMode(hdc) == modes[i].Mode, "%d: %d\n", modes[i].Mode, GetPolyFillMode(hdc));
        PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
        Outline(hdc, &Figures[0]);
        ok(Middle() == modes[i].Middle, "%d: middle %d\n", modes[i].Mode, Middle());
    }

    /* The mode is saved and restored */
    saved = SaveDC(hdc);
    SetPolyFillMode(hdc, ALTERNATE);
    RestoreDC(hdc, saved);
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    Outline(hdc, &Figures[0]);
    ok(GetPolyFillMode(hdc) == WINDING && Middle(), "mode %d, middle %d\n", GetPolyFillMode(hdc), Middle());

    /* The mode counts when the path is filled, not when it is made */
    SetPolyFillMode(hdc, ALTERNATE);
    Path(&Figures[0]);
    SetPolyFillMode(hdc, WINDING);
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    FillPath(hdc);
    ok(Middle(), "The middle is empty\n");
    SetPolyFillMode(hdc, ALTERNATE);
}

/* Figures that reach far beyond the surface: the visible part, soon */
static void Test_Far(void)
{
    static const int counts[] = { 4, 4 };
    static const POINT points[] =
    {
        { -1000000, -1000000 }, { 1000000, -1000000 }, { 1000000, 1000000 }, { -1000000, 1000000 },
        { 10, -999900 }, { 30, -999900 }, { 30, 999900 }, { 10, 999900 }
    };
    static const POINT triangle[] = { { -1000000, -1000000 }, { 1000000, 1000000 }, { -1000000, 1000000 } };
    DWORD start = GetTickCount();

    SetPolyFillMode(hdc, ALTERNATE);
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    ok(PolyPolygon(hdc, points, counts, 2), "Failed\n");
    ok(Filled() == EDGE * 20, "%d pixels\n", Filled());
    ok(!Middle(), "The middle is filled\n");
    SetPolyFillMode(hdc, WINDING);
    ok(PolyPolygon(hdc, points, counts, 2), "Failed\n");
    ok(Filled() == EDGE * EDGE, "%d pixels\n", Filled());
    SetPolyFillMode(hdc, ALTERNATE);
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    ok(Polygon(hdc, triangle, 3), "Failed\n");
    ok(Filled() == 780, "%d pixels\n", Filled());
    ok(Hash() == 0x1df349ed, "Another picture, 0x%08lx\n", Hash());
    ok(GetTickCount() - start < 2000, "%lu ms\n", GetTickCount() - start);
}

/* The corners of a turned or slanted figure lie between the pixels, the fill reaches exactly to them. The third corner of
   a Rectangle is where the other three put it, which can be 1/16 pixel away from that of the Polygon. */
static void Test_Transform(void)
{
    static const XFORM turned = { 0.8f, 0.6f, -0.6f, 0.8f, 20.0f, 2.0f };
    static const XFORM slanted = { 1.0f, 0.0f, 0.5f, 1.0f, 2.0f, 2.0f };
    static const POINT corners[] = { { 1, 1 }, { 22, 1 }, { 22, 22 }, { 1, 22 } };
    static const struct
    {
        const char *Name;
        const XFORM *Transform;
        BOOL Rectangle;
        int Pixels;
        ULONG Hash;
    } tests[] =
    {
        { "turned Rectangle", &turned, TRUE, 444, 0x13f10689 },
        { "turned Polygon", &turned, FALSE, 442, 0x6a6c24e1 },
        { "slanted Rectangle", &slanted, TRUE, 441, 0x1cd05f20 },
        { "slanted Polygon", &slanted, FALSE, 441, 0x1cd05f20 },
    };
    int i, saved;
    BOOL drawn;

    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
        saved = SaveDC(hdc);
        SetGraphicsMode(hdc, GM_ADVANCED);
        ok(SetWorldTransform(hdc, tests[i].Transform), "%s: no transform\n", tests[i].Name);
        if (tests[i].Rectangle)
            drawn = Rectangle(hdc, 1, 1, 22, 22);
        else
            drawn = Polygon(hdc, corners, ARRAYSIZE(corners));
        RestoreDC(hdc, saved);
        ok(drawn, "%s failed\n", tests[i].Name);
        ok(Filled() == tests[i].Pixels, "%s: %d pixels, expected %d\n", tests[i].Name, Filled(), tests[i].Pixels);
        ok(Hash() == tests[i].Hash, "%s: another picture, 0x%08lx\n", tests[i].Name, Hash());
    }
}

/* An outline that runs around a column again and again: many edges on thousands of rows, nearly all of them outside */
static void Test_ManyEdges(void)
{
    enum { ROUNDS = 201, FAR_AWAY = 14000 };
    static const struct { int Top, Bottom, Pixels; } s_Columns[] =
    {
        { -FAR_AWAY, FAR_AWAY, 25 * EDGE },
        { -FAR_AWAY, 20, 25 * 20 },
        { 20, FAR_AWAY, 25 * (EDGE - 20) },
        /* So far away that the polygons are cut first */
        { -2 * FAR_AWAY, 2 * FAR_AWAY, 25 * EDGE },
    };
    static POINT points[ROUNDS * 4];
    static INT counts[ROUNDS];
    int i, c, mode, way;
    BOOL ret;

    for (c = 0; c < ARRAYSIZE(s_Columns); c++)
    {
        for (i = 0; i < ROUNDS; i++)
        {
            counts[i] = 4;
            points[4 * i].x = points[4 * i + 3].x = 5;
            points[4 * i + 1].x = points[4 * i + 2].x = 30;
            points[4 * i].y = points[4 * i + 1].y = s_Columns[c].Top;
            points[4 * i + 2].y = points[4 * i + 3].y = s_Columns[c].Bottom;
        }

        for (mode = ALTERNATE; mode <= WINDING; mode++)
        {
            SetPolyFillMode(hdc, mode);
            for (way = 0; way < 2; way++)
            {
                PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
                if (way == 0)
                    ret = Polygon(hdc, points, ARRAYSIZE(points));
                else
                    ret = PolyPolygon(hdc, points, counts, ROUNDS);
                ok(ret, "Column %d, mode %d, way %d failed\n", c, mode, way);
                ok(Filled() == s_Columns[c].Pixels, "Column %d, mode %d, way %d: %d pixels\n", c, mode, way, Filled());
            }
        }
    }
    SetPolyFillMode(hdc, ALTERNATE);
}

/* The time of a polygon follows from the rows that are seen, not from the ones above them */
static void Test_Bounds(void)
{
    enum { EDGES = 100000, ROUNDS = 50101 };
    POINT *points = HeapAlloc(GetProcessHeap(), 0, ROUNDS * 4 * sizeof(POINT));
    DWORD start;
    BOOL ret;
    int i;

    ok(points != NULL, "No memory\n");
    if (!points)
        return;

    /* A line that runs up and down, from far above to the row 20. The lines of a pair lie on each other. */
    for (i = 0; i < EDGES; i++)
    {
        points[i].x = 5 + (i / 2) % 25;
        points[i].y = (i & 1) ? 20 : -14000;
    }
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    start = GetTickCount();
    ret = Polygon(hdc, points, EDGES);
    GdiFlush();
    start = GetTickCount() - start;
    ok(ret, "Failed\n");
    ok(start < 5000, "%lu ms\n", start);
    trace("%d edges, 14000 rows above the surface: %lu ms\n", EDGES, start);

    /* All of it below the surface, and all of it above */
    for (i = 0; i < EDGES; i++)
        points[i].y += 15000;
    PatBlt(hdc, 0, 0, EDGE, EDGE, BLACKNESS);
    ok(Polygon(hdc, points, EDGES), "Failed\n");
    ok(Filled() == 0, "%d pixels\n", Filled());
    for (i = 0; i < EDGES; i++)
        points[i].y -= 15100;
    ok(Polygon(hdc, points, EDGES), "Failed\n");
    ok(Filled() == 0, "%d pixels\n", Filled());

    /* More than four million crossings on the rows that are seen. The limit is one of ours. */
    if (is_reactos())
    {
        for (i = 0; i < ROUNDS; i++)
        {
            points[4 * i].x = points[4 * i + 3].x = 5;
            points[4 * i + 1].x = points[4 * i + 2].x = 30;
            points[4 * i].y = points[4 * i + 1].y = -100;
            points[4 * i + 2].y = points[4 * i + 3].y = 100;
        }
        ok(!Polygon(hdc, points, ROUNDS * 4), "Above the limit, and no failure\n");
        ok(Filled() == 0, "%d pixels\n", Filled());
    }
    HeapFree(GetProcessHeap(), 0, points);
}

START_TEST(PolyFillMode)
{
    BITMAPINFO info;
    HBITMAP bitmap;
    HGDIOBJ old;

    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = EDGE;
    info.bmiHeader.biHeight = -EDGE;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;

    hdc = CreateCompatibleDC(NULL);
    bitmap = CreateDIBSection(hdc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    ok(hdc != NULL && bitmap != NULL, "No canvas\n");
    if (!hdc || !bitmap)
        return;
    old = SelectObject(hdc, bitmap);
    SelectObject(hdc, GetStockObject(WHITE_BRUSH));
    SelectObject(hdc, GetStockObject(NULL_PEN));

    Test_Modes();
    Test_Figures();
    Test_Far();
    Test_ManyEdges();
    Test_Bounds();
    Test_Transform();

    SelectObject(hdc, old);
    DeleteObject(bitmap);
    DeleteDC(hdc);
}
