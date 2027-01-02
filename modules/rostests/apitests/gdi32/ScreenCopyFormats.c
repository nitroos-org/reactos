/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bitmaps of every color depth are copied to the screen and back
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Only the eight colors with all or nothing of red, green and blue are used: a screen of any depth has them, also one of 16 colors.
 */

#include "precomp.h"

#define CX 41
#define CY 13
#define MARGIN 3

/* 32 stays the first: windows are drawn in this depth, and nothing else is tried on a screen where it does not arrive */
static const WORD gDepths[] = { 32, 24, 16, 8, 4, 1 };

typedef struct
{
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[8];
} INFO;

/* Bit 2 red, bit 1 green, bit 0 blue */
static COLORREF Color(int i)
{
    return RGB((i & 4) ? 255 : 0, (i & 2) ? 255 : 0, (i & 1) ? 255 : 0);
}

/* 16 bits per pixel do not give 255 back on every system */
static int Index(COLORREF color)
{
    return (GetRValue(color) >= 128 ? 4 : 0) | (GetGValue(color) >= 128 ? 2 : 0) | (GetBValue(color) >= 128 ? 1 : 0);
}

static int Pattern(int x, int y, WORD depth)
{
    int i = (x * 3 + y * 5 + x / 7) & 7;

    return depth == 1 ? ((i & 1) ? 4 : 3) : i;
}

static HBITMAP CreateDib(HDC hdc, WORD depth)
{
    INFO bmi;
    PVOID bits;
    int i;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = CX;
    bmi.bmiHeader.biHeight = -CY;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = depth;
    if (depth <= 8)
    {
        bmi.bmiHeader.biClrUsed = depth == 1 ? 2 : 8;
        for (i = 0; i < (int)bmi.bmiHeader.biClrUsed; i++)
        {
            /* One bit: the two colors of Pattern */
            COLORREF color = Color(depth == 1 ? 3 + i : i);

            bmi.bmiColors[i].rgbRed = GetRValue(color);
            bmi.bmiColors[i].rgbGreen = GetGValue(color);
            bmi.bmiColors[i].rgbBlue = GetBValue(color);
        }
    }
    return CreateDIBSection(hdc, (BITMAPINFO *)&bmi, DIB_RGB_COLORS, &bits, NULL, 0);
}

/* A copy from (sx,sy) of a bitmap to x,y on the screen, and from there into bitmaps; FALSE: nothing arrives on the screen */
static BOOL Test(HDC hdcScreen, int x, int y, WORD depth, int sx, int sy)
{
    HDC hdcSrc = CreateCompatibleDC(hdcScreen), hdcDst = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmSrc = CreateDib(hdcScreen, depth), hbmDst;
    int cx = CX - sx - 2, cy = CY - sy - 1;
    int i, j, d, bad, index;
    BOOL ret, bArrived = FALSE;

    SelectObject(hdcSrc, hbmSrc);
    for (j = 0; j < CY; j++)
        for (i = 0; i < CX; i++)
            SetPixelV(hdcSrc, i, j, Color(Pattern(i, j, depth)));

    /* White all around, so that a pixel too many is seen */
    PatBlt(hdcScreen, x - MARGIN, y - MARGIN, cx + 2 * MARGIN, cy + 2 * MARGIN, WHITENESS);
    ret = BitBlt(hdcScreen, x, y, cx, cy, hdcSrc, sx, sy, SRCCOPY);
    ok(ret, "%d bpp: the copy to the screen at %d failed\n", depth, x);

    bad = 0;
    for (j = -MARGIN; j < cy + MARGIN; j++)
    {
        for (i = -MARGIN; i < cx + MARGIN; i++)
        {
            int expected = (i < 0 || j < 0 || i >= cx || j >= cy) ? 7 : Pattern(sx + i, sy + j, depth);

            index = Index(GetPixel(hdcScreen, x + i, y + j));
            if (index != expected)
            {
                if (!bad++)
                    ok(0, "%d bpp at %d: screen pixel %d,%d is %d, not %d\n", depth, x, i, j, index, expected);
            }
            else if (expected != 7)
            {
                bArrived = TRUE;
            }
        }
    }
    ok(!bad, "%d bpp at %d: %d pixels of the screen\n", depth, x, bad);
    if (!bArrived)
        goto Done;

    for (d = 0; d < (int)_countof(gDepths); d++)
    {
        if (gDepths[d] == 1)
            continue;
        hbmDst = CreateDib(hdcScreen, gDepths[d]);
        hbmDst = SelectObject(hdcDst, hbmDst);
        PatBlt(hdcDst, 0, 0, CX, CY, BLACKNESS);
        /* To an odd place, with a border that stays */
        ret = BitBlt(hdcDst, 1, 1, cx, cy, hdcScreen, x, y, SRCCOPY);
        ok(ret, "%d bpp at %d: the copy from the screen to %d bpp failed\n", depth, x, gDepths[d]);
        bad = 0;
        for (j = 0; j < CY; j++)
        {
            for (i = 0; i < CX; i++)
            {
                int expected = (i < 1 || j < 1 || i >= cx + 1 || j >= cy + 1) ? 0 : Pattern(sx + i - 1, sy + j - 1, depth);

                index = Index(GetPixel(hdcDst, i, j));
                if (index != expected && !bad++)
                    ok(0, "%d bpp at %d: pixel %d,%d in %d bpp is %d, not %d\n", depth, x, i, j, gDepths[d], index, expected);
            }
        }
        ok(!bad, "%d bpp at %d: %d pixels in %d bpp\n", depth, x, bad, gDepths[d]);
        DeleteObject(SelectObject(hdcDst, hbmDst));
    }

Done:
    DeleteDC(hdcSrc);
    DeleteDC(hdcDst);
    DeleteObject(hbmSrc);
    return bArrived;
}

/* A mirrored copy of the same size from a bitmap: it is on the screen, or the call says that it is not */
static void TestMirrored(HDC hdcScreen, int x, int y, BOOL bHorizontal)
{
    HDC hdcSrc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmSrc = CreateDib(hdcScreen, 32);
    int i, j, drawn = 0;
    BOOL ret;

    hbmSrc = SelectObject(hdcSrc, hbmSrc);
    PatBlt(hdcSrc, 0, 0, CX, CY, BLACKNESS);
    PatBlt(hdcScreen, x, y, CX, CY, WHITENESS);
    if (bHorizontal)
        ret = StretchBlt(hdcScreen, x + CX - 1, y, -CX, CY, hdcSrc, 0, 0, CX, CY, SRCCOPY);
    else
        ret = StretchBlt(hdcScreen, x, y + CY - 1, CX, -CY, hdcSrc, 0, 0, CX, CY, SRCCOPY);

    /* Not at the edges */
    for (j = 2; j < CY - 2; j++)
        for (i = 2; i < CX - 2; i++)
            if (Index(GetPixel(hdcScreen, x + i, y + j)) == 0)
                drawn++;
    ok(drawn == (ret ? (CX - 4) * (CY - 4) : 0), "mirrored %s: returned %d, %d pixels drawn\n",
       bHorizontal ? "left to right" : "top to bottom", ret, drawn);

    DeleteObject(SelectObject(hdcSrc, hbmSrc));
    DeleteDC(hdcSrc);
}

/* A copy from the screen to the screen, the two parts overlap; with bClip only three columns of it are drawn */
static void TestOverlap(HDC hdcScreen, int x, int y, int dx, int dy, BOOL bClip)
{
    HDC hdcSrc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmSrc = CreateDib(hdcScreen, 32);
    HRGN hrgn, hrgnColumn;
    int i, j, bad = 0;
    BOOL ret;

    hbmSrc = SelectObject(hdcSrc, hbmSrc);
    for (j = 0; j < CY; j++)
        for (i = 0; i < CX; i++)
            SetPixelV(hdcSrc, i, j, Color(Pattern(i, j, 32)));
    BitBlt(hdcScreen, x, y, CX, CY, hdcSrc, 0, 0, SRCCOPY);

    if (bClip)
    {
        hrgn = CreateRectRgn(x + dx, y + dy, x + dx + 12, y + dy + CY);
        for (i = 14; i <= 28; i += 14)
        {
            hrgnColumn = CreateRectRgn(x + dx + i, y + dy, x + dx + i + 12, y + dy + CY);
            CombineRgn(hrgn, hrgn, hrgnColumn, RGN_OR);
            DeleteObject(hrgnColumn);
        }
        SelectClipRgn(hdcScreen, hrgn);
        DeleteObject(hrgn);
    }
    ret = BitBlt(hdcScreen, x + dx, y + dy, CX, CY, hdcScreen, x, y, SRCCOPY);
    SelectClipRgn(hdcScreen, NULL);
    ok(ret, "the copy by %d,%d failed, clip %d\n", dx, dy, bClip);

    for (j = 0; j < CY; j++)
    {
        for (i = 0; i < CX; i++)
        {
            if (bClip && (i >= 40 || i % 14 >= 12))
                continue;
            if (Index(GetPixel(hdcScreen, x + dx + i, y + dy + j)) != Pattern(i, j, 32))
                bad++;
        }
    }
    ok(!bad, "copied by %d,%d, clip %d: %d wrong pixels\n", dx, dy, bClip, bad);

    DeleteObject(SelectObject(hdcSrc, hbmSrc));
    DeleteDC(hdcSrc);
}

START_TEST(ScreenCopyFormats)
{
    HWND hwnd;
    HDC hdc;
    MSG msg;
    int i, x;

    /* The screen is drawn on only where this window is */
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE, 40, 40, 120, 60, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    if (!hwnd)
    {
        skip("no window, error %lu\n", GetLastError());
        return;
    }
    UpdateWindow(hwnd);
    for (i = 0; i < 20; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }

    hdc = GetDC(NULL);
    trace("%d bits per pixel, %d planes\n", GetDeviceCaps(hdc, BITSPIXEL), GetDeviceCaps(hdc, PLANES));
    for (i = 0; i < (int)_countof(gDepths); i++)
    {
        /* Every place in a byte of eight pixels */
        for (x = 48; x < 56; x++)
        {
            if (!Test(hdc, x, 50, gDepths[i], x & 3, x & 1))
                break;
        }
        if (x < 56)
            break;
    }
    if (i == (int)_countof(gDepths))
    {
        TestMirrored(hdc, 50, 50, TRUE);
        TestMirrored(hdc, 50, 50, FALSE);
        for (i = 0; i < 16; i++)
            TestOverlap(hdc, 70, 60, (i & 1) ? 5 : -5, (i & 4) ? ((i & 2) ? 3 : -3) : 0, i >= 8);
    }
    ReleaseDC(NULL, hdc);
    DestroyWindow(hwnd);
}
