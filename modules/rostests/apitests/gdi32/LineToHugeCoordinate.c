/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LineTo and Polyline to a far away point on a 256 x 256 DIB
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows (2026-12-10), pen at (0, 0), end point (n, n / 2):
 *   n = 3.2e7, 6.4e7, 1.3e8: LineTo returns TRUE and 256 pixels are set
 *   n = 2e9:                 LineTo returns FALSE and no pixel is set
 *   Polyline of two points to n = 2e9: returns TRUE and 1 pixel is set
 *
 * Boundary measured on Windows 10.0.19045.2006 (solid pen, any start point): LineTo fails with
 * last error 87 (ERROR_INVALID_PARAMETER) and draws nothing when a coordinate of the end point has
 * |v| >= 2^27 - 1 (134217727); +-(2^27 - 2) is accepted. The start point counts the same way (a
 * MoveToEx there succeeds). Dashed pens are not covered here.
 *
 * VERIFY ON ORACLE (not measured, so not tested here): Polyline and PolylineTo to 2e9 with a pen of
 * width 5, and LineTo inside an open path.
 */

#include "precomp.h"

#define D 256

static LONG CountSet(const DWORD *px)
{
    LONG c = 0;
    int i;

    for (i = 0; i < D * D; i++)
        if ((px[i] & 0xffffff) != 0xffffff)
            c++;
    return c;
}

START_TEST(LineToHugeCoordinate)
{
    static const int Ns[] = { 32000000, 64000000, 130000000, 2000000000 };
    BITMAPINFO bi;
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *px = NULL;
    HBITMAP bm, oldbm;
    HPEN pen, oldpen;
    POINT pt[2];
    BOOL ret;
    int i;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = D;
    bi.bmiHeader.biHeight = -D;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bm = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (!bm || !px)
    {
        skip("no DIB section\n");
        DeleteDC(hdc);
        return;
    }
    oldbm = SelectObject(hdc, bm);
    pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
    oldpen = SelectObject(hdc, pen);

    for (i = 0; i < (int)(sizeof(Ns) / sizeof(Ns[0])); i++)
    {
        LONG n = Ns[i], set;

        memset(px, 0xff, D * D * 4);
        MoveToEx(hdc, 0, 0, NULL);
        ret = LineTo(hdc, n, n / 2);
        GdiFlush();
        set = CountSet(px);
        if (n < 2000000000)
        {
            ok(ret == TRUE, "LineTo n=%ld: ret %d\n", n, ret);
            ok(set == 256, "LineTo n=%ld: %ld pixels\n", n, set);
        }
        else
        {
            ok(ret == FALSE, "LineTo n=%ld: ret %d\n", n, ret);
            ok(set == 0, "LineTo n=%ld: %ld pixels\n", n, set);
        }
    }

    /* Boundary cells: end point (v, 10) and a far start point */
    for (i = 0; i < 4; i++)
    {
        static const LONG Vs[] = { 134217726, 134217727, -134217726, -134217727 };
        BOOL fail = (i == 1 || i == 3);

        memset(px, 0xff, D * D * 4);
        MoveToEx(hdc, 5, 5, NULL);
        SetLastError(0xdeadbeef);
        ret = LineTo(hdc, Vs[i], 10);
        ok(ret == !fail, "LineTo end %ld: ret %d\n", Vs[i], ret);
        if (fail)
        {
            ok(GetLastError() == ERROR_INVALID_PARAMETER, "LineTo end %ld: error %lu\n", Vs[i], GetLastError());
            GdiFlush();
            ok(CountSet(px) == 0, "LineTo end %ld: %ld pixels\n", Vs[i], CountSet(px));
        }

        memset(px, 0xff, D * D * 4);
        MoveToEx(hdc, Vs[i], 10, NULL);
        SetLastError(0xdeadbeef);
        ret = LineTo(hdc, 10, 10);
        ok(ret == !fail, "LineTo start %ld: ret %d\n", Vs[i], ret);
        if (fail)
            ok(GetLastError() == ERROR_INVALID_PARAMETER, "LineTo start %ld: error %lu\n", Vs[i], GetLastError());
    }

    memset(px, 0xff, D * D * 4);
    pt[0].x = 0;
    pt[0].y = 0;
    pt[1].x = 2000000000;
    pt[1].y = 1000000000;
    ret = Polyline(hdc, pt, 2);
    GdiFlush();
    ok(ret == TRUE, "Polyline n=2e9: ret %d\n", ret);
    ok(CountSet(px) == 1, "Polyline n=2e9: %ld pixels\n", CountSet(px));

    /* The pen of the DC is the one that was selected last, also for the first call after the selection: a solid
       pen fails at 134217727 and a dashed pen draws, whichever pen was used before (the line brush of the DC is
       updated lazily; reading it too early used the previous pen). Dashed pens are not covered by the measurement
       above; that they are not stopped here is what the older test LineHugeCoords expects of them. */
    {
        HPEN dash = CreatePen(PS_DASH, 1, RGB(0, 0, 0));
        int k;

        for (k = 0; k < 4; k++)
        {
            BOOL toDash = (k & 1) == 0;

            SelectObject(hdc, toDash ? dash : pen);
            memset(px, 0xff, D * D * 4);
            MoveToEx(hdc, 5, 5, NULL);
            SetLastError(0xdeadbeef);
            ret = LineTo(hdc, 134217727, 10);
            GdiFlush();
            if (toDash)
                ok(ret == TRUE && CountSet(px) != 0, "k=%d dashed: ret %d, %ld pixels\n", k, ret, CountSet(px));
            else
                ok(ret == FALSE && GetLastError() == ERROR_INVALID_PARAMETER && CountSet(px) == 0,
                   "k=%d solid: ret %d, error %lu, %ld pixels\n", k, ret, GetLastError(), CountSet(px));
        }
        SelectObject(hdc, pen);
        DeleteObject(dash);
    }

    SelectObject(hdc, oldpen);
    SelectObject(hdc, oldbm);
    DeleteObject(pen);
    DeleteObject(bm);
    DeleteDC(hdc);
}
