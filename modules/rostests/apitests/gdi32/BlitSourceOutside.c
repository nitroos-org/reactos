/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     PlgBlt and GdiTransparentBlt with a source rectangle that reaches out of the source bitmap
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (build 19045).
 */

#include "precomp.h"

#define CX_DST 40
#define CY_DST 30
#define CX_SRC 20
#define CY_SRC 16
#define X_DST 5
#define Y_DST 4

#define COL_DST RGB(0x20, 0x40, 0x60)

static const struct { const char *name; int cx, cy, xSrc, ySrc; } rects[] =
{
    { "one column too wide", 21, 16, 0, 0 },
    { "too wide and too high", 29, 24, 0, 0 },
    { "larger on all sides", 30, 24, -3, -2 },
};

/* The left and the right half in two colours, the last row and the last column white */
static COLORREF SourceColor(int x, int y)
{
    if (x == CX_SRC - 1 || y == CY_SRC - 1)
        return RGB(0xFF, 0xFF, 0xFF);
    return x < CX_SRC / 2 ? RGB(0xF0, 0x30, 0x10) : RGB(0x10, 0xE0, 0x50);
}

static HDC CreateSurface(int cx, int cy, HBITMAP *phbm)
{
    HDC hdcScreen = GetDC(NULL), hdc = CreateCompatibleDC(NULL);

    *phbm = CreateCompatibleBitmap(hdcScreen, cx, cy);
    SelectObject(hdc, *phbm);
    ReleaseDC(NULL, hdcScreen);
    return hdc;
}

static void Test(int i, BOOL bPlg)
{
    const char *func = bPlg ? "PlgBlt" : "GdiTransparentBlt";
    HBITMAP hbmDst, hbmSrc;
    HDC hdcDst = CreateSurface(CX_DST, CY_DST, &hbmDst), hdcSrc = CreateSurface(CX_SRC, CY_SRC, &hbmSrc);
    HBRUSH hbr = CreateSolidBrush(COL_DST);
    RECT rc = { 0, 0, CX_DST, CY_DST };
    int x, y, bad = 0, xBad = 0, yBad = 0;
    COLORREF colBad = 0;
    DWORD err;
    BOOL ret;

    FillRect(hdcDst, &rc, hbr);
    for (y = 0; y < CY_SRC; y++)
        for (x = 0; x < CX_SRC; x++)
            SetPixel(hdcSrc, x, y, SourceColor(x, y));

    SetLastError(0xBEEF);
    if (bPlg)
    {
        POINT apt[3] = { { X_DST, Y_DST }, { X_DST + rects[i].cx, Y_DST }, { X_DST, Y_DST + rects[i].cy } };

        ret = PlgBlt(hdcDst, apt, hdcSrc, rects[i].xSrc, rects[i].ySrc, rects[i].cx, rects[i].cy, NULL, 0, 0);
        ok(ret == TRUE, "%s, %s: returned %d\n", func, rects[i].name, ret);
    }
    else
    {
        ret = GdiTransparentBlt(hdcDst, X_DST, Y_DST, rects[i].cx, rects[i].cy,
                                hdcSrc, rects[i].xSrc, rects[i].ySrc, rects[i].cx, rects[i].cy, RGB(1, 2, 3));
        err = GetLastError();
        ok(ret == FALSE, "%s, %s: returned %d\n", func, rects[i].name, ret);
        ok(err == ERROR_INVALID_PARAMETER, "%s, %s: error %lu\n", func, rects[i].name, err);
    }

    /* PlgBlt draws the part of the source that exists, GdiTransparentBlt nothing */
    for (y = 0; y < CY_DST; y++)
    {
        for (x = 0; x < CX_DST; x++)
        {
            int xs = x - X_DST + rects[i].xSrc, ys = y - Y_DST + rects[i].ySrc;
            BOOL bDrawn = bPlg && xs >= 0 && ys >= 0 && xs < CX_SRC && ys < CY_SRC;
            COLORREF col = GetPixel(hdcDst, x, y);

            if (col != (bDrawn ? SourceColor(xs, ys) : COL_DST) && !bad++)
            {
                xBad = x;
                yBad = y;
                colBad = col;
            }
        }
    }
    ok(bad == 0, "%s, %s: %d wrong pixels, the first at %d,%d is %06lx\n", func, rects[i].name, bad, xBad, yBad, colBad);

    DeleteObject(hbr);
    DeleteDC(hdcDst);
    DeleteDC(hdcSrc);
    DeleteObject(hbmDst);
    DeleteObject(hbmSrc);
}

/* The refusal does not depend on what the clip of the target lets through, nor on the size of the target */
static void TestClip(BOOL bAlpha)
{
    static const struct { const char *name; int x, y; RECT rcClip; } clips[] =
    {
        { "no clip", X_DST, Y_DST, { 0, 0, CX_DST, CY_DST } },
        { "target left of the bitmap", -60, Y_DST, { 0, 0, CX_DST, CY_DST } },
        { "target below the bitmap", X_DST, 40, { 0, 0, CX_DST, CY_DST } },
        { "clip beside the target", X_DST, Y_DST, { 0, 0, 3, 3 } },
        { "empty clip", X_DST, Y_DST, { 0, 0, 0, 0 } },
        { "clip on the part without a source", X_DST, Y_DST, { 27, 5, 33, 12 } },
    };
    static const struct { int cx, cy, xSrc, ySrc; BOOL bInside; } sources[] =
    {
        { CX_SRC, CY_SRC, 0, 0, TRUE }, { 29, 24, 0, 0, FALSE }, { 30, 24, -3, -2, FALSE },
        { CX_SRC, CY_SRC, 5000, 5000, FALSE }
    };
    const char *func = bAlpha ? "GdiAlphaBlend" : "GdiTransparentBlt";
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 128, 0 };
    HBITMAP hbmDst, hbmSrc;
    HDC hdcDst = CreateSurface(CX_DST, CY_DST, &hbmDst), hdcSrc = CreateSurface(CX_SRC, CY_SRC, &hbmSrc);
    int c, s, wider;

    for (c = 0; c < (int)_countof(clips); c++)
    {
        HRGN hrgn = CreateRectRgnIndirect(&clips[c].rcClip);

        SelectClipRgn(hdcDst, hrgn);
        DeleteObject(hrgn);
        for (s = 0; s < (int)_countof(sources); s++)
        {
            for (wider = 0; wider <= 2; wider += 2)
            {
                DWORD err;
                BOOL ret;

                SetLastError(0);
                if (bAlpha)
                    ret = GdiAlphaBlend(hdcDst, clips[c].x, clips[c].y, sources[s].cx + wider, sources[s].cy, hdcSrc,
                                        sources[s].xSrc, sources[s].ySrc, sources[s].cx, sources[s].cy, bf);
                else
                    ret = GdiTransparentBlt(hdcDst, clips[c].x, clips[c].y, sources[s].cx + wider, sources[s].cy, hdcSrc,
                                            sources[s].xSrc, sources[s].ySrc, sources[s].cx, sources[s].cy, RGB(1, 2, 3));
                err = GetLastError();
                ok(ret == sources[s].bInside && err == (sources[s].bInside ? 0 : ERROR_INVALID_PARAMETER),
                   "%s, %s, source %d,%d %dx%d, %d wider: returned %d, error %lu\n", func, clips[c].name,
                   sources[s].xSrc, sources[s].ySrc, sources[s].cx, sources[s].cy, wider, ret, err);
            }
        }
    }

    DeleteDC(hdcDst);
    DeleteDC(hdcSrc);
    DeleteObject(hbmDst);
    DeleteObject(hbmSrc);
}

#define CX_KIND 64
#define CY_KIND 32

/* A window (bpp 0) or a memory DC with a DIB section */
static HDC CreateKind(int bpp, HWND hwnd, HBITMAP *phbm)
{
    struct { BITMAPINFOHEADER bmih; RGBQUAD colors[256]; } bmi;
    void *bits;
    HDC hdc;
    int i;

    *phbm = NULL;
    if (bpp == 0)
        return GetDC(hwnd);

    memset(&bmi, 0, sizeof(bmi));
    bmi.bmih.biSize = sizeof(bmi.bmih);
    bmi.bmih.biWidth = CX_KIND;
    bmi.bmih.biHeight = -CY_KIND;
    bmi.bmih.biPlanes = 1;
    bmi.bmih.biBitCount = bpp;
    for (i = 0; i < 256; i++)
    {
        bmi.colors[i].rgbRed = bpp == 1 ? (i ? 0xF0 : 0x10) : i;
        bmi.colors[i].rgbGreen = (i * 7) & 0xFF;
        bmi.colors[i].rgbBlue = 255 - i;
    }
    hdc = CreateCompatibleDC(NULL);
    *phbm = CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(hdc, *phbm);
    return hdc;
}

static void DeleteKind(HDC hdc, HWND hwnd, HBITMAP hbm)
{
    if (hbm)
    {
        DeleteDC(hdc);
        DeleteObject(hbm);
    }
    else
    {
        ReleaseDC(hwnd, hdc);
    }
}

/* PlgBlt of an upright rectangle draws what BitBlt draws, whatever the two bitmaps are */
static void TestPlgKinds(void)
{
    static const int kinds[] = { 32, 24, 16, 8, 1, 0 };
    static const struct { int xSrc, ySrc, cx, cy; } areas[] = { { 0, 0, 20, 16 }, { 44, 16, 29, 24 }, { -3, -2, 30, 24 } };
    HBITMAP hbmDst, hbmSrc;
    HDC hdcDst, hdcSrc;
    int d, s, a, x, y;
    HWND hwndDst, hwndSrc;

    hwndDst = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"static", L"", WS_POPUP | WS_VISIBLE,
                              40, 40, CX_KIND, CY_KIND, NULL, NULL, NULL, NULL);
    hwndSrc = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"static", L"", WS_POPUP | WS_VISIBLE,
                              140, 40, CX_KIND, CY_KIND, NULL, NULL, NULL, NULL);
    UpdateWindow(hwndDst);
    UpdateWindow(hwndSrc);

    for (d = 0; d < (int)_countof(kinds); d++)
    {
        for (s = 0; s < (int)_countof(kinds); s++)
        {
            hdcDst = CreateKind(kinds[d], hwndDst, &hbmDst);
            hdcSrc = CreateKind(kinds[s], hwndSrc, &hbmSrc);
            for (y = 0; y < CY_KIND; y++)
                for (x = 0; x < CX_KIND; x++)
                    SetPixel(hdcSrc, x, y, ((x / 5 + y / 3) & 1) ? RGB(0xF0, 0x30, 0x10) : RGB(0x10, 0x20, 0xE0));

            for (a = 0; a < (int)_countof(areas); a++)
            {
                POINT apt[3] = { { 5, 4 }, { 5 + areas[a].cx, 4 }, { 5, 4 + areas[a].cy } };
                COLORREF expected[CY_KIND][CX_KIND];
                int bad = 0, drawn = 0;
                BOOL ret;

                PatBlt(hdcDst, 0, 0, CX_KIND, CY_KIND, WHITENESS);
                BitBlt(hdcDst, 5, 4, areas[a].cx, areas[a].cy, hdcSrc, areas[a].xSrc, areas[a].ySrc, SRCCOPY);
                for (y = 0; y < CY_KIND; y++)
                {
                    for (x = 0; x < CX_KIND; x++)
                    {
                        expected[y][x] = GetPixel(hdcDst, x, y);
                        drawn += expected[y][x] != GetPixel(hdcDst, 0, 0);
                    }
                }

                PatBlt(hdcDst, 0, 0, CX_KIND, CY_KIND, WHITENESS);
                ret = PlgBlt(hdcDst, apt, hdcSrc, areas[a].xSrc, areas[a].ySrc, areas[a].cx, areas[a].cy, NULL, 0, 0);
                for (y = 0; y < CY_KIND; y++)
                    for (x = 0; x < CX_KIND; x++)
                        bad += GetPixel(hdcDst, x, y) != expected[y][x];
                ok(ret == TRUE, "PlgBlt, %d bpp to %d bpp, area %d: returned %d\n", kinds[s], kinds[d], a, ret);
                ok(bad == 0 && drawn != 0, "PlgBlt, %d bpp to %d bpp, area %d: %d of %d pixels differ from BitBlt\n",
                   kinds[s], kinds[d], a, bad, drawn);
            }
            DeleteKind(hdcDst, hwndDst, hbmDst);
            DeleteKind(hdcSrc, hwndSrc, hbmSrc);
        }
    }
    DestroyWindow(hwndDst);
    DestroyWindow(hwndSrc);
}

START_TEST(BlitSourceOutside)
{
    int i;

    TestClip(FALSE);
    TestClip(TRUE);
    TestPlgKinds();

    for (i = 0; i < (int)_countof(rects); i++)
    {
        Test(i, TRUE);
        Test(i, FALSE);
    }
}
