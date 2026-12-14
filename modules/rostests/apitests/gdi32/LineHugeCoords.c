/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LineTo, Polyline, PolyBezier and StrokePath with long lines and end points near the ends of the
 *              coordinate range: the line rasteriser stepped along the whole line, also where it left the surface
 *              (a line to the end of the range took tens of seconds), a solid line that reached the coordinate
 *              MAXLONG met "% cStyles" with cStyles == 0, and a user style whose segments add up to 2^32 was a
 *              division by zero. Every call must return at once, and the pixels on the surface must be those of the
 *              whole line (position, error term and dash phase as if the line had been stepped from its start).
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIMS 256
#define SLOW_MS 2000

static DWORD *g_bits;
static HDC g_dc;
/* a 32-bit process on a 64-bit system (WoW64) */
static BOOL g_wow64;

static void Clear(void)
{
    int i;

    for (i = 0; i < DIMS * DIMS; i++)
        g_bits[i] = 0xFFFFFF;
}

static int CountInk(void)
{
    int i, n = 0;

    GdiFlush();
    for (i = 0; i < DIMS * DIMS; i++)
        if ((g_bits[i] & 0xFFFFFF) != 0xFFFFFF)
            n++;
    return n;
}

/* The window of the ink: x and y range, false when nothing is drawn */
static BOOL InkBox(LONG *x0, LONG *x1, LONG *y0, LONG *y1)
{
    int x, y;
    BOOL any = FALSE;

    GdiFlush();
    *x0 = *y0 = DIMS;
    *x1 = *y1 = -1;
    for (y = 0; y < DIMS; y++)
        for (x = 0; x < DIMS; x++)
            if ((g_bits[y * DIMS + x] & 0xFFFFFF) != 0xFFFFFF)
            {
                any = TRUE;
                if (x < *x0) *x0 = x;
                if (x > *x1) *x1 = x;
                if (y < *y0) *y0 = y;
                if (y > *y1) *y1 = y;
            }
    return any;
}

/* A line with a pen that is not solid takes its end points as signed 28-bit values (measured on Windows) */
static LONG Wrap28(LONG v)
{
    return (LONG)((((ULONG)v + 0x08000000UL) & 0x0FFFFFFFUL) - 0x08000000UL);
}

/* What Windows draws for the nine far lines of test_ExactPixelsFar with PS_DASH and with the user style {3,2}:
   the number of pixels and their window */
typedef struct { int ink; LONG x0, x1, y0, y1; } FARROW;

static const FARROW g_farDash[] =
{
    { 77, 41, 120, 0, 100 }, { 120, 120, 242, 100, 255 }, { 102, 0, 120, 100, 231 }, { 77, 120, 211, 0, 100 },
    { 5, 50, 54, 0, 0 }, { 4, 51, 54, 0, 0 }, { 5, 0, 0, 130, 134 }, { 18, 3, 20, 3, 20 }, { 17, 0, 16, 0, 16 },
};

static const FARROW g_farUser32[] =
{
    { 63, 43, 120, 2, 100 }, { 96, 120, 242, 100, 255 }, { 81, 3, 120, 100, 228 }, { 63, 120, 210, 2, 100 },
    { 5, 50, 54, 0, 0 }, { 3, 52, 54, 0, 0 }, { 5, 0, 0, 130, 134 }, { 15, 0, 20, 0, 20 }, { 14, 0, 19, 0, 19 },
};

typedef struct { LONG x1, y1, x2, y2; } SEG;

typedef struct
{
    const char *name;
    int cStyles;
    DWORD aStyles[8];
} PENDEF;

static const PENDEF g_pens[] =
{
    { "solid", 0, { 0 } },
    { "us{3,2}", 2, { 3, 2 } },
    { "us{4,1,2,1}", 4, { 4, 1, 2, 1 } },
    { "us{2,1,3}", 3, { 2, 1, 3 } },
};

static HPEN MakePen(const PENDEF *pd)
{
    LOGBRUSH lb;

    lb.lbStyle = BS_SOLID;
    lb.lbColor = RGB(0, 0, 0);
    lb.lbHatch = 0;
    if (pd->cStyles == 0)
        return CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    return ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, pd->cStyles, pd->aStyles);
}

/* The pixels of a line on the surface, from the definition of the stepping: along the axis of the larger delta
   (x when the deltas are equal) the coordinate is a + s * i for i = 0 .. D - 1, along the other one
   a + s * ((E + i * m) / D), E being half a step and, where the other coordinate increases, one less (a position
   exactly half way between two pixels takes the one with the smaller coordinate). The line is drawn in the
   segments of the style with an even index, the pattern counted forwards or, when that axis runs down, backwards
   from its start; a style with an odd number of segments is the list twice. */
static void RefLine(LONG x1, LONG y1, LONG x2, LONG y2, const PENDEF *pd, BYTE *ex)
{
    LONGLONG dx = (LONGLONG)x2 - x1, dy = (LONGLONG)y2 - y1;
    LONGLONG adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    LONGLONG sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    BOOL bX = adx >= ady;
    LONGLONG D = bX ? adx : ady, m = bX ? ady : adx, i, a, b, sa, sb, v, size = 0, E;
    int k, n = pd->cStyles * ((pd->cStyles & 1) ? 2 : 1);

    for (k = 0; k < n; k++)
        size += 3 * (LONGLONG)pd->aStyles[k % pd->cStyles];
    if (D == 0)
        return;
    a = bX ? x1 : y1; sa = bX ? sx : sy;        /* the axis that counts */
    b = bX ? y1 : x1; sb = bX ? sy : sx;        /* the other one */
    E = (sb > 0) ? (D - 1) / 2 : D / 2;

    for (v = 0; v < DIMS; v++)
    {
        LONGLONG c;

        i = (v - a) * sa;
        if (i < 0 || i >= D)
            continue;
        c = b + sb * ((E + i * m) / D);
        if (c < 0 || c >= DIMS)
            continue;
        if (pd->cStyles)
        {
            LONGLONG q = sa > 0 ? i : -i, cum = 0;

            q %= size;
            if (q < 0) q += size;
            for (k = 0; k < n; k++)
            {
                cum += 3 * (LONGLONG)pd->aStyles[k % pd->cStyles];
                if (q < cum)
                    break;
            }
            if (k & 1)
                continue;
        }
        if (bX)
            ex[c * DIMS + v] = 1;
        else
            ex[v * DIMS + c] = 1;
    }
}

static int Compare(const BYTE *ex)
{
    int i, bad = 0;

    GdiFlush();
    for (i = 0; i < DIMS * DIMS; i++)
    {
        BOOL drawn = (g_bits[i] & 0xFFFFFF) != 0xFFFFFF;

        if (drawn != (ex[i] != 0))
            bad++;
    }
    return bad;
}

/* Lines through the view with an end far out: the pixels on the surface are those of the whole line, for all
   directions and slopes, both ways round, solid and dashed */
static void test_ExactPixels(void)
{
    static const LONG d[][2] =
    {
        { 100000000, 37 }, { 99999999, 99999999 }, { 70000, 69999 }, { 65537, 1 }, { 123457, 654321 },
        { 1, 100000000 }, { 50000000, 0 }, { 0, 50000000 }, { 99999999, 1 }, { 3000000, 2999999 },
    };
    static BYTE ex[DIMS * DIMS];
    int ip, id, sgnx, sgny, rev;

    for (ip = 0; ip < (int)_countof(g_pens); ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);
        int bad = 0, n = 0, drawn = 0;

        for (id = 0; id < (int)_countof(d); id++)
        {
            for (sgnx = -1; sgnx <= 1; sgnx += 2)
            {
                for (sgny = -1; sgny <= 1; sgny += 2)
                {
                    for (rev = 0; rev < 2; rev++)
                    {
                        LONG ax = 100 + id * 7, ay = 90 + id * 5;
                        LONG bx = ax + sgnx * d[id][0], by = ay + sgny * d[id][1];
                        DWORD t = GetTickCount();
                        int nb;

                        Clear();
                        ZeroMemory(ex, sizeof(ex));
                        if (!rev)
                        {
                            MoveToEx(g_dc, ax, ay, NULL);
                            LineTo(g_dc, bx, by);
                            RefLine(ax, ay, bx, by, &g_pens[ip], ex);
                        }
                        else
                        {
                            MoveToEx(g_dc, bx, by, NULL);
                            LineTo(g_dc, ax, ay);
                            RefLine(bx, by, ax, ay, &g_pens[ip], ex);
                        }
                        ok(GetTickCount() - t < SLOW_MS, "%s: line took %lu ms\n", g_pens[ip].name, GetTickCount() - t);
                        nb = Compare(ex);
                        bad += nb;
                        drawn += CountInk();
                        n++;
                        if (nb)
                            ok(0, "%s: (%ld,%ld)-(%ld,%ld): %d pixels differ from the line\n", g_pens[ip].name,
                               rev ? bx : ax, rev ? by : ay, rev ? ax : bx, rev ? ay : by, nb);
                    }
                }
            }
        }
        ok(bad == 0, "%s: %d pixels differ in %d lines\n", g_pens[ip].name, bad, n);
        ok(drawn > 0, "%s: nothing drawn\n", g_pens[ip].name);
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
}

/* The lines 0, 3, 5 and 7 of the far list run from the start point to the left (or up) of it once wrapped; the pixels of
   the line are the same as on Windows but the dash pattern starts at the other end (the engine draws every line from its
   left or upper point, Windows starts the pattern at the point the line starts from). Known: todo until the engine
   walks the pattern from the start point. */
static BOOL FarReversed(int is)
{
    return is == 0 || is == 3 || is == 5 || is == 7;
}

static void CheckFarRow(const FARROW *r, int is, const char *pen)
{
    LONG x0, x1, y0, y1;
    int ink = CountInk();
    BOOL any = InkBox(&x0, &x1, &y0, &y1);
    BOOL same = ink == r->ink && any && x0 == r->x0 && x1 == r->x1 && y0 == r->y0 && y1 == r->y1;

    todo_if(FarReversed(is))
    ok(same, "%s: line %d: %d pixels in x %ld..%ld y %ld..%ld, expected %d in x %ld..%ld y %ld..%ld\n", pen, is,
       ink, x0, x1, y0, y1, r->ink, r->x0, r->x1, r->y0, r->y1);
}

/* Lines of 2^30 steps and more, which the 32 bit error term of the old stepping got wrong (a line to the corner of the
   range was drawn as a horizontal one). These lines are taken as they are, without wrapping the end points to 28 bits
   the way Windows does for some calls: when that is done the end points here change. */
static void test_ExactPixelsFar(void)
{
    static const SEG s[] =
    {
        { 120, 100, 2147483120, 100 + 1073741000 },
        { 120, 100, -2147482880, 100 - 1073741000 },
        { 120, 100, 120 + 1500000000, 100 + 2000000000 },
        { 120, 100, 120 - 1500000000, 100 - 1999999000 },
        { 50, -2147483647 - 1, 60, 2147483647 },
        { 60, 2147483647, 50, -2147483647 - 1 },
        { -2147483647 - 1, 130, 2147483647, 140 },
        { 20, 20, 2147483647, 2147483647 },
        { 2147483647, 2147483647, 20, 20 },
    };
    static BYTE ex[DIMS * DIMS];
    int ip, is;

    for (ip = 0; ip < (int)_countof(g_pens); ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);

        for (is = 0; is < (int)_countof(s); is++)
        {
            DWORD t = GetTickCount();
            int nb;
            BOOL ret;
            DWORD err;

            Clear();
            ZeroMemory(ex, sizeof(ex));
            MoveToEx(g_dc, s[is].x1, s[is].y1, NULL);
            SetLastError(0xDEADBEEF);
            ret = LineTo(g_dc, s[is].x2, s[is].y2);
            err = GetLastError();
            /* A solid pen fails LineTo, nothing drawn, when a coordinate of the start or the end point has
               |v| >= 2^27 - 1; every line of this list has one (measured on Windows for each of them). The last
               error is ERROR_INVALID_PARAMETER in a 64-bit process and stays as it was in a 32-bit one (WoW64).
               A dashed pen and a user style pen take no such check: the line is drawn and the call succeeds. */
            if (g_pens[ip].cStyles == 0)
            {
                ok(!ret, "%s: line %d: LineTo succeeded\n", g_pens[ip].name, is);
                ok(err == (g_wow64 ? 0xDEADBEEF : ERROR_INVALID_PARAMETER), "%s: line %d: error %lu\n",
                   g_pens[ip].name, is, err);
            }
            else
            {
                ok(ret, "%s: line %d: LineTo failed\n", g_pens[ip].name, is);
                ok(err == 0xDEADBEEF, "%s: line %d: error %lu\n", g_pens[ip].name, is, err);
                RefLine(Wrap28(s[is].x1), Wrap28(s[is].y1), Wrap28(s[is].x2), Wrap28(s[is].y2), &g_pens[ip], ex);
            }
            ok(GetTickCount() - t < SLOW_MS, "%s: line %d took %lu ms\n", g_pens[ip].name, is, GetTickCount() - t);
            nb = Compare(ex);
            ok(nb == 0, "%s: line %d: %d pixels differ from the line\n", g_pens[ip].name, is, nb);
            if (!strcmp(g_pens[ip].name, "us{3,2}"))
                CheckFarRow(&g_farUser32[is], is, "us{3,2}");
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
}

/* PS_DASH takes the same nine lines, with the end points wrapped as the user styles */
static void test_FarDashed(void)
{
    static const SEG s[] =
    {
        { 120, 100, 2147483120, 100 + 1073741000 },
        { 120, 100, -2147482880, 100 - 1073741000 },
        { 120, 100, 120 + 1500000000, 100 + 2000000000 },
        { 120, 100, 120 - 1500000000, 100 - 1999999000 },
        { 50, -2147483647 - 1, 60, 2147483647 },
        { 60, 2147483647, 50, -2147483647 - 1 },
        { -2147483647 - 1, 130, 2147483647, 140 },
        { 20, 20, 2147483647, 2147483647 },
        { 2147483647, 2147483647, 20, 20 },
    };
    HPEN pen = CreatePen(PS_DASH, 1, RGB(0, 0, 0)), old = SelectObject(g_dc, pen);
    int is;

    for (is = 0; is < (int)_countof(s); is++)
    {
        BOOL ret;
        DWORD err;

        Clear();
        MoveToEx(g_dc, s[is].x1, s[is].y1, NULL);
        SetLastError(0xDEADBEEF);
        ret = LineTo(g_dc, s[is].x2, s[is].y2);
        err = GetLastError();
        ok(ret, "PS_DASH line %d: LineTo failed\n", is);
        ok(err == 0xDEADBEEF, "PS_DASH line %d: error %lu\n", is, err);
        CheckFarRow(&g_farDash[is], is, "PS_DASH");
    }
    SelectObject(g_dc, old);
    DeleteObject(pen);
}

/* An ordinary line afterwards (and a short one with a style) still gives the exact pixels */
static void test_OrdinaryLines(void)
{
    static BYTE ex[DIMS * DIMS];
    static const LONG l[][4] =
    {
        { 20, 20, 230, 200 }, { 230, 200, 20, 20 }, { 20, 200, 230, 20 }, { 230, 20, 20, 200 },
        { 10, 100, 240, 100 }, { 120, 5, 120, 250 }, { 5, 5, 250, 250 }, { 250, 5, 5, 250 },
        { 60, 10, 200, 14 }, { 10, 60, 14, 200 },
    };
    int ip, i;

    for (ip = 0; ip < (int)_countof(g_pens); ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);

        for (i = 0; i < (int)_countof(l); i++)
        {
            int nb;

            Clear();
            ZeroMemory(ex, sizeof(ex));
            MoveToEx(g_dc, l[i][0], l[i][1], NULL);
            LineTo(g_dc, l[i][2], l[i][3]);
            RefLine(l[i][0], l[i][1], l[i][2], l[i][3], &g_pens[ip], ex);
            nb = Compare(ex);
            ok(nb == 0, "%s: (%ld,%ld)-(%ld,%ld): %d pixels differ\n", g_pens[ip].name, l[i][0], l[i][1], l[i][2],
               l[i][3], nb);
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
}

static const SEG g_ext[] =
{
    { 20, 20, 2147483647, 2147483647 },
    { 20, 20, 2147483647, 20 },
    { 20, 20, 20, 2147483647 },
    { -2147483647 - 1, -2147483647 - 1, 2147483647, 2147483647 },
    { -2147483647 - 1, 100, 2147483647, 150 },
    { -1000000000, -500000000, 1000000000, 500000000 },
    { 100, 2147483647, 100, -2147483647 - 1 },
    { -2147483647 - 1, -2147483647 - 1, 5, 5 },
    { 50, -2147483647, 60, 2147483647 },
    { 5, 2147483647, 5, 10 },                       /* solid line that reaches y == MAXLONG */
    { 1073741824, 1073741824, 2147483647, 2147483647 }, /* 2^30 steps to x == y == MAXLONG: % cStyles with 0 */
    { 5, 1073741824, 10, 2147483647 },              /* the same along y */
    { 2147483647, 2147483647, 1073741824, 1073741824 },
    { 2147483647, 2147483647, 100, 100 },
    { 2147483647, 20, 20, 40 },
    { 0, 0, 134217727, 100000000 },
    { -134217728, 20, 134217727, 30 },
};

/* Every kind of call with extreme end points returns in time and leaves the DC usable */
static void test_NoStall(void)
{
    static BYTE ex[DIMS * DIMS];
    int ip, is, op;
    char what[96];

    for (ip = 0; ip < 3; ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);

        for (is = 0; is < (int)_countof(g_ext); is++)
        {
            for (op = 0; op < 4; op++)
            {
                const SEG *s = &g_ext[is];
                POINT p[4];
                DWORD t;
                int nb;

                Clear();
                t = GetTickCount();
                switch (op)
                {
                case 0:
                    MoveToEx(g_dc, s->x1, s->y1, NULL);
                    LineTo(g_dc, s->x2, s->y2);
                    break;
                case 1:
                    p[0].x = s->x1; p[0].y = s->y1; p[1].x = s->x2; p[1].y = s->y2;
                    Polyline(g_dc, p, 2);
                    break;
                case 2:
                    p[0].x = s->x1; p[0].y = s->y1; p[1] = p[0];
                    p[2].x = s->x2; p[2].y = s->y2; p[3] = p[2];
                    PolyBezier(g_dc, p, 4);
                    break;
                default:
                    BeginPath(g_dc);
                    MoveToEx(g_dc, s->x1, s->y1, NULL);
                    LineTo(g_dc, s->x2, s->y2);
                    EndPath(g_dc);
                    StrokePath(g_dc);
                    break;
                }
                StringCchPrintfA(what, _countof(what), "%s op %d seg %d", g_pens[ip].name, op, is);
                ok(GetTickCount() - t < SLOW_MS, "%s: took %lu ms\n", what, GetTickCount() - t);

                /* the DC is usable: an ordinary line has its exact pixels */
                Clear();
                ZeroMemory(ex, sizeof(ex));
                MoveToEx(g_dc, 20, 30, NULL);
                LineTo(g_dc, 200, 90);
                RefLine(20, 30, 200, 90, &g_pens[ip], ex);
                nb = Compare(ex);
                ok(nb == 0, "%s: ordinary line afterwards: %d pixels differ\n", what, nb);
            }
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
}

/* The radial lines of a Pie and the line of a Chord with a huge box are lines of this kind: with a styled pen they
   have to return at once as well, and the pattern is that of the whole line (they are no longer cut before the
   rasteriser) */
static void test_PieChordStyled(void)
{
    static const int box[][4] =
    {
        { 2147483646, 129, -2147483615, 390 },
        { -2147483647 - 1, -2147483647 - 1, 2147483647, 2147483647 },
        { -134217728, -134217728, 134217727, 134217727 },
        { -1000000, 100, 1000000, 150 },
        { 20, 128 - 50000, 20 + 100000, 128 + 50000 },
    };
    static const int rad[][4] = { { 200, 184, 242, 187 }, { 0, 0, 255, 255 }, { 2147483647, -2147483647 - 1, -2147483647 - 1, 2147483647 } };
    int ip, ib, ir, dir;

    SelectObject(g_dc, GetStockObject(NULL_BRUSH));
    for (ip = 1; ip < 3; ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);

        for (ib = 0; ib < (int)_countof(box); ib++)
        {
            for (ir = 0; ir < (int)_countof(rad); ir++)
            {
                for (dir = 0; dir < 2; dir++)
                {
                    DWORD t = GetTickCount();

                    SetArcDirection(g_dc, dir ? AD_CLOCKWISE : AD_COUNTERCLOCKWISE);
                    Clear();
                    Chord(g_dc, box[ib][0], box[ib][1], box[ib][2], box[ib][3], rad[ir][0], rad[ir][1], rad[ir][2], rad[ir][3]);
                    Pie(g_dc, box[ib][0], box[ib][1], box[ib][2], box[ib][3], rad[ir][0], rad[ir][1], rad[ir][2], rad[ir][3]);
                    ok(GetTickCount() - t < SLOW_MS, "%s box %d radials %d: Chord and Pie took %lu ms\n", g_pens[ip].name, ib, ir,
                       GetTickCount() - t);
                }
            }
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
    SetArcDirection(g_dc, AD_COUNTERCLOCKWISE);
    SelectObject(g_dc, GetStockObject(WHITE_BRUSH));
}

/* The segments of this style add up to 2^32: no division by zero, the line is drawn */
static void test_StyleSumWraps(void)
{
    LOGBRUSH lb;
    DWORD st[3] = { 0x7FFFFFFF, 0x7FFFFFFF, 2 };
    HPEN pen, old;
    DWORD t;

    lb.lbStyle = BS_SOLID;
    lb.lbColor = RGB(0, 0, 0);
    lb.lbHatch = 0;
    pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 3, st);
    if (!pen)
    {
        skip("no pen\n");
        return;
    }
    old = SelectObject(g_dc, pen);
    Clear();
    t = GetTickCount();
    MoveToEx(g_dc, 10, 10, NULL);
    LineTo(g_dc, 200, 120);
    MoveToEx(g_dc, 200, 10, NULL);
    LineTo(g_dc, 10, 120);
    ok(GetTickCount() - t < SLOW_MS, "took %lu ms\n", GetTickCount() - t);
    ok(CountInk() > 0, "nothing drawn\n");
    SelectObject(g_dc, old);
    DeleteObject(pen);
}

/* Many segments of ordinary length (up to 65536 steps) that cross the view: each one must cost its visible part
   only, not the steps outside the surface (a Polyline of 60000 points crossing a 256 pixel view from 30000 pixels
   outside it) */
static void test_ManySegments(void)
{
    enum { NPT = 60000, FAR_OUT = 30000 };
    static BYTE ex[DIMS * DIMS];
    POINT *pt;
    int ip, j;

    pt = HeapAlloc(GetProcessHeap(), 0, NPT * sizeof(POINT));
    if (!pt)
    {
        skip("no memory\n");
        return;
    }
    for (j = 0; j < NPT; j++)
    {
        pt[j].x = (j & 1) ? DIMS + FAR_OUT : -FAR_OUT;
        pt[j].y = (j * 7) % DIMS;
    }

    for (ip = 0; ip < 2; ip++)
    {
        HPEN pen = MakePen(&g_pens[ip]), old = SelectObject(g_dc, pen);
        DWORD t;
        int nb;

        Clear();
        ZeroMemory(ex, sizeof(ex));
        t = GetTickCount();
        ok(Polyline(g_dc, pt, NPT), "%s: Polyline failed\n", g_pens[ip].name);
        GdiFlush();
        ok(GetTickCount() - t < SLOW_MS, "%s: Polyline of %d points took %lu ms\n", g_pens[ip].name, NPT,
           GetTickCount() - t);
        if (ip == 0)
        {
            /* (the solid pen only: whether the dash pattern goes on from one segment to the next is not tested here) */
            for (j = 1; j < NPT; j++)
                RefLine(pt[j - 1].x, pt[j - 1].y, pt[j].x, pt[j].y, &g_pens[ip], ex);
            nb = Compare(ex);
            ok(nb == 0, "%s: %d pixels differ from the lines\n", g_pens[ip].name, nb);
        }
        else
        {
            ok(CountInk() > 0, "%s: nothing drawn\n", g_pens[ip].name);
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
    HeapFree(GetProcessHeap(), 0, pt);
}

/* Polyline, PolyBezier and StrokePath keep device coordinates as 28 bit numbers, as Windows does (measured there:
   (20,20) to (2^28 + 100, 120) draws 100 pixels, the end point is (100, 120)) */
static void test_Wrap28(void)
{
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0)), old = SelectObject(g_dc, pen);
    POINT p[4];
    int n;

    p[0].x = 20; p[0].y = 20; p[1].x = 0x10000000 + 100; p[1].y = 120;

    Clear();
    ok(Polyline(g_dc, p, 2), "Polyline failed\n");
    n = CountInk();
    ok(n == 100, "Polyline: %d pixels drawn, expected 100\n", n);

    Clear();
    BeginPath(g_dc);
    MoveToEx(g_dc, 20, 20, NULL);
    LineTo(g_dc, 0x10000000 + 100, 120);
    EndPath(g_dc);
    StrokePath(g_dc);
    n = CountInk();
    ok(n == 100, "StrokePath: %d pixels drawn, expected 100\n", n);

    SelectObject(g_dc, old);
    DeleteObject(pen);
}

/* The same lines on the screen DC: the display driver's own line function, if it has one (the VGA driver steps whole
   lines), must return too */
static void test_ScreenDC(void)
{
    HDC hdc = GetDC(NULL);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0)), old;
    int is;

    if (!hdc)
    {
        skip("no screen DC\n");
        return;
    }
    old = SelectObject(hdc, pen);
    for (is = 0; is < (int)_countof(g_ext); is++)
    {
        DWORD t = GetTickCount();
        POINT p[2];

        MoveToEx(hdc, g_ext[is].x1, g_ext[is].y1, NULL);
        LineTo(hdc, g_ext[is].x2, g_ext[is].y2);
        p[0].x = g_ext[is].x1; p[0].y = g_ext[is].y1; p[1].x = g_ext[is].x2; p[1].y = g_ext[is].y2;
        Polyline(hdc, p, 2);
        /* (the VGA driver's fallback reads the planar screen back into a bitmap: seconds a call in an emulator) */
        ok(GetTickCount() - t < 30000, "screen DC: line %d took %lu ms\n", is, GetTickCount() - t);
    }
    SelectObject(hdc, old);
    DeleteObject(pen);
    ReleaseDC(NULL, hdc);
}

/* The segments of a built-in or user style of a cosmetic pen are units of three pixels, counted along the axis
   the line steps (x for a horizontal line, at 1:2 and at 45 degrees), the pattern starting at the first point */
static BOOL ColumnHasInk(int x)
{
    int y;

    for (y = 0; y < DIMS; y++)
        if ((g_bits[y * DIMS + x] & 0xFFFFFF) != 0xFFFFFF)
            return TRUE;
    return FALSE;
}

static void test_DashUnits(void)
{
    static const LONG lines[3][4] = { { 10, 50, 230, 50 }, { 10, 20, 230, 130 }, { 10, 10, 200, 200 } };
    static const struct
    {
        const char *name;
        int style;          /* PS_* of a CreatePen pen, or -1 for a user style */
        int cStyles;
        DWORD aStyles[5];
        int cRuns;          /* the pattern in pixels: on, off, on, off ... */
        int aRuns[10];
        int total;          /* ink in a 220 pixel horizontal line */
    } pens[] =
    {
        { "PS_DASH", PS_DASH, 0, { 0 }, 2, { 18, 6 }, 166 },
        { "PS_DOT", PS_DOT, 0, { 0 }, 2, { 3, 3 }, 111 },
        { "PS_DASHDOT", PS_DASHDOT, 0, { 0 }, 4, { 9, 6, 3, 6 }, 112 },
        { "PS_DASHDOTDOT", PS_DASHDOTDOT, 0, { 0 }, 6, { 9, 3, 3, 3, 3, 3 }, 139 },
        { "us{3,2}", -1, 2, { 3, 2 }, 2, { 9, 6 }, 135 },
        { "us{1,1,4,2}", -1, 4, { 1, 1, 4, 2 }, 4, { 3, 3, 12, 6 }, 138 },
        { "us{5}", -1, 1, { 5 }, 2, { 15, 15 }, 115 },
        /* an odd number of segments: the second turn of the list draws what the first one skipped */
        { "us{2,1,3}", -1, 3, { 2, 1, 3 }, 6, { 6, 3, 9, 6, 3, 9 }, 112 },
        { "us{1,2,3,4,5}", -1, 5, { 1, 2, 3, 4, 5 }, 10, { 3, 6, 9, 12, 15, 3, 6, 9, 12, 15 }, 112 },
    };
    LOGBRUSH lb = { BS_SOLID, RGB(0, 0, 0), 0 };
    int ip, il, x;

    for (ip = 0; ip < (int)_countof(pens); ip++)
    {
        HPEN pen, old;

        if (pens[ip].style >= 0)
            pen = CreatePen(pens[ip].style, 1, RGB(0, 0, 0));
        else
            pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, pens[ip].cStyles, pens[ip].aStyles);
        old = SelectObject(g_dc, pen);
        for (il = 0; il < 3; il++)
        {
            int size = 0, k, bad = 0, ink = 0;

            for (k = 0; k < pens[ip].cRuns; k++)
                size += pens[ip].aRuns[k];
            Clear();
            MoveToEx(g_dc, lines[il][0], lines[il][1], NULL);
            LineTo(g_dc, lines[il][2], lines[il][3]);
            GdiFlush();
            for (x = lines[il][0]; x < lines[il][0] + 110; x++)
            {
                int q = (x - lines[il][0]) % size, c = 0;
                BOOL on;

                for (k = 0; k < pens[ip].cRuns; k++)
                {
                    c += pens[ip].aRuns[k];
                    if (q < c)
                        break;
                }
                on = !(k & 1);
                if (ColumnHasInk(x) != on)
                    bad++;
            }
            ok(bad == 0, "%s line %d: %d of 110 columns differ from the pattern\n", pens[ip].name, il, bad);
            if (il == 0)
            {
                for (x = 0; x < DIMS; x++)
                    ink += ((g_bits[50 * DIMS + x] & 0xFFFFFF) != 0xFFFFFF);
                ok(ink == pens[ip].total, "%s: %d pixels in the row, expected %d\n", pens[ip].name, ink, pens[ip].total);
            }
        }
        SelectObject(g_dc, old);
        DeleteObject(pen);
    }
}

/* A line whose position along the smaller delta is exactly half way between two pixels takes the pixel with the
   smaller coordinate, in all eight directions, in x- and y-major lines, from either end: the offset of the other
   coordinate of the pixels from the start is 0 0 1 1 2 2 ... where that coordinate increases, and
   0 -1 -1 -2 -2 ... where it decreases */
static void CheckTieLine(int x1, int y1, int x2, int y2)
{
    BOOL bX = abs(x2 - x1) >= abs(y2 - y1);
    int sb = bX ? (y2 > y1 ? 1 : -1) : (x2 > x1 ? 1 : -1);
    int i, j, got, want;

    Clear();
    MoveToEx(g_dc, x1, y1, NULL);
    LineTo(g_dc, x2, y2);
    GdiFlush();
    for (i = 0; i < 14; i++)
    {
        int c = bX ? x1 + (x2 > x1 ? i : -i) : y1 + (y2 > y1 ? i : -i);

        got = -1000;
        for (j = 0; j < DIMS; j++)
        {
            BOOL on = bX ? ((g_bits[j * DIMS + c] & 0xFFFFFF) != 0xFFFFFF) : ((g_bits[c * DIMS + j] & 0xFFFFFF) != 0xFFFFFF);

            if (on)
            {
                got = j - (bX ? y1 : x1);
                break;
            }
        }
        want = (sb > 0) ? i / 2 : -((i + 1) / 2);
        ok(got == want, "(%d,%d)-(%d,%d) step %d: offset %d, expected %d\n", x1, y1, x2, y2, i, got, want);
    }
}

static void test_TieRounding(void)
{
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0)), old = SelectObject(g_dc, pen);
    int sx, sy, cx = 120, cy = 120;

    for (sy = -1; sy <= 1; sy += 2)
    {
        for (sx = -1; sx <= 1; sx += 2)
        {
            CheckTieLine(cx, cy, cx + sx * 100, cy + sy * 50);
            CheckTieLine(cx + sx * 100, cy + sy * 50, cx, cy);
            CheckTieLine(cx, cy, cx + sx * 50, cy + sy * 100);
            CheckTieLine(cx + sx * 50, cy + sy * 100, cx, cy);
        }
    }
    SelectObject(g_dc, old);
    DeleteObject(pen);
}

/* PS_ALTERNATE is a solid line from CreatePen and one pixel drawn, one skipped from ExtCreatePen; a user style
   with a segment of length 0 is refused with ERROR_INVALID_PARAMETER */
static void test_AlternateAndZeroStyles(void)
{
    static const DWORD zero1[] = { 0, 3 }, zero2[] = { 3, 0 }, zero3[] = { 2, 0, 1 };
    LOGBRUSH lb = { BS_SOLID, RGB(0, 0, 0), 0 };
    HPEN pen, old;
    LOGPEN lp;
    int x, bad, ink;

    pen = CreatePen(PS_ALTERNATE, 1, RGB(0, 0, 0));
    ok(pen != NULL, "CreatePen(PS_ALTERNATE) failed\n");
    ZeroMemory(&lp, sizeof(lp));
    lp.lopnStyle = 0xDEAD;
    ok(GetObjectW(pen, sizeof(lp), &lp) == sizeof(lp), "GetObject failed\n");
    ok(lp.lopnStyle == PS_SOLID, "CreatePen(PS_ALTERNATE): style %lu\n", lp.lopnStyle);
    old = SelectObject(g_dc, pen);
    Clear();
    MoveToEx(g_dc, 10, 50, NULL);
    LineTo(g_dc, 230, 50);
    ink = CountInk();
    ok(ink == 220, "CreatePen(PS_ALTERNATE): %d pixels, expected 220\n", ink);
    Clear();
    MoveToEx(g_dc, 10, 20, NULL);
    LineTo(g_dc, 230, 130);
    ink = CountInk();
    ok(ink == 220, "CreatePen(PS_ALTERNATE), slope 1:2: %d pixels, expected 220\n", ink);
    SelectObject(g_dc, old);
    DeleteObject(pen);

    pen = ExtCreatePen(PS_COSMETIC | PS_ALTERNATE, 1, &lb, 0, NULL);
    ok(pen != NULL, "ExtCreatePen(PS_ALTERNATE) failed\n");
    old = SelectObject(g_dc, pen);
    Clear();
    MoveToEx(g_dc, 10, 50, NULL);
    LineTo(g_dc, 230, 50);
    GdiFlush();
    for (x = 10, bad = 0; x < 230; x++)
        bad += (((g_bits[50 * DIMS + x] & 0xFFFFFF) != 0xFFFFFF) != !((x - 10) & 1));
    ok(bad == 0, "ExtCreatePen(PS_ALTERNATE): %d pixels of the row differ from one on, one off\n", bad);
    ok(CountInk() == 110, "ExtCreatePen(PS_ALTERNATE): %d pixels\n", CountInk());
    Clear();
    MoveToEx(g_dc, 10, 20, NULL);
    LineTo(g_dc, 230, 130);
    GdiFlush();
    for (x = 10, bad = 0; x < 230; x++)
    {
        BOOL on = ColumnHasInk(x);

        bad += (on != !((x - 10) & 1));
    }
    ok(bad == 0, "ExtCreatePen(PS_ALTERNATE), slope 1:2: %d columns differ\n", bad);
    SelectObject(g_dc, old);
    DeleteObject(pen);

    SetLastError(0xDEADBEEF);
    pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 2, zero1);
    ok(pen == NULL, "ExtCreatePen with the style {0,3} succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    if (pen) DeleteObject(pen);
    SetLastError(0xDEADBEEF);
    pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 2, zero2);
    ok(pen == NULL, "ExtCreatePen with the style {3,0} succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    if (pen) DeleteObject(pen);
    SetLastError(0xDEADBEEF);
    pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 3, zero3);
    ok(pen == NULL, "ExtCreatePen with the style {2,0,1} succeeded\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "error %lu\n", GetLastError());
    if (pen) DeleteObject(pen);
}

/* A line far longer than the surface still draws its visible part with LineTo and with a Polyline of two points
   (every end point up to 16 million steps): one pixel in each column of the 256 x 256 surface */
static void test_LongLineVisible(void)
{
    static const LONG ns[] = { 400000, 500000, 1000000, 2000000, 4000000, 8000000, 16000000 };
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0)), old = SelectObject(g_dc, pen);
    int i;

    for (i = 0; i < (int)_countof(ns); i++)
    {
        POINT pt[2];
        BOOL ret;
        int ink;

        Clear();
        MoveToEx(g_dc, 0, 0, NULL);
        ret = LineTo(g_dc, ns[i], ns[i] / 2);
        ink = CountInk();
        ok(ret, "LineTo(%ld) failed\n", ns[i]);
        ok(ink == DIMS, "LineTo(%ld): %d pixels, expected %d\n", ns[i], ink, DIMS);

        Clear();
        pt[0].x = 0; pt[0].y = 0; pt[1].x = ns[i]; pt[1].y = ns[i] / 2;
        ret = Polyline(g_dc, pt, 2);
        ink = CountInk();
        ok(ret, "Polyline(%ld) failed\n", ns[i]);
        ok(ink == DIMS, "Polyline(%ld): %d pixels, expected %d\n", ns[i], ink, DIMS);
    }
    SelectObject(g_dc, old);
    DeleteObject(pen);
}

START_TEST(LineHugeCoords)
{
    BITMAPINFO bi;
    HBITMAP bmp, bmpOld;

    if (!IsWow64Process(GetCurrentProcess(), &g_wow64))
        g_wow64 = FALSE;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = DIMS;
    bi.bmiHeader.biHeight = -DIMS;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_dc = CreateCompatibleDC(NULL);
    bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    if (!g_dc || !bmp || !g_bits)
    {
        skip("no DIB\n");
        return;
    }
    bmpOld = SelectObject(g_dc, bmp);
    SetROP2(g_dc, R2_COPYPEN);

    test_DashUnits();
    test_TieRounding();
    test_AlternateAndZeroStyles();
    test_LongLineVisible();
    test_OrdinaryLines();
    test_ExactPixels();
    test_ExactPixelsFar();
    test_FarDashed();
    test_Wrap28();
    test_ScreenDC();
    test_PieChordStyled();
    test_StyleSumWraps();
    test_NoStall();
    test_ManySegments();

    SelectObject(g_dc, bmpOld);
    DeleteObject(bmp);
    DeleteDC(g_dc);
}
