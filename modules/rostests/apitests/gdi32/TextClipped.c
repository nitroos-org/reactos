/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ETO_CLIPPED keeps exactly the part of the text inside the rectangle, with a rotated font too
 *
 * This asserts the documented meaning of ETO_CLIPPED, underline and strike-out included.
 * It is not a measurement of Windows.
 */

#include "precomp.h"

#define SIZE_XY 200

static DWORD *g_bits;
static DWORD g_full[SIZE_XY * SIZE_XY];

static int Draw(HDC hdc, UINT options, const RECT *prc, int x, int y, const INT *dx)
{
    static const WCHAR text[] = L"Gantt Chart";
    int i, ink = 0;

    memset(g_bits, 0xff, SIZE_XY * SIZE_XY * sizeof(DWORD));
    ok(ExtTextOutW(hdc, x, y, options, prc, text, ARRAYSIZE(text) - 1, dx), "ExtTextOutW failed\n");
    GdiFlush();
    for (i = 0; i < SIZE_XY * SIZE_XY; i++)
        ink += (g_bits[i] & 0xffffff) != 0xffffff;
    return ink;
}

/* exact: the pixels inside must also be those of the unclipped text */
static void CompareEx(HDC hdc, int esc, const char *what, const RECT *prc, int x, int y, const INT *dx, BOOL exact)
{
    RECT dev = *prc;
    LONG t;
    int i, inside = 0, outside = 0, wrong = 0, ink;

    /* the rectangle in pixels, which need not be ordered */
    ok(LPtoDP(hdc, (POINT *)&dev, 2), "LPtoDP failed\n");
    if (dev.left > dev.right) { t = dev.left; dev.left = dev.right; dev.right = t; }
    if (dev.top > dev.bottom) { t = dev.top; dev.top = dev.bottom; dev.bottom = t; }

    Draw(hdc, 0, NULL, x, y, dx);
    memcpy(g_full, g_bits, sizeof(g_full));
    ink = Draw(hdc, ETO_CLIPPED, prc, x, y, dx);

    for (i = 0; i < SIZE_XY * SIZE_XY; i++)
    {
        POINT pt = { i % SIZE_XY, i / SIZE_XY };

        if (PtInRect(&dev, pt))
        {
            inside += (g_full[i] & 0xffffff) != 0xffffff;
            wrong += (g_bits[i] & 0xffffff) != (g_full[i] & 0xffffff);
        }
        else
        {
            outside += (g_bits[i] & 0xffffff) != 0xffffff;
        }
    }
    ok(inside > 0, "esc %d %s: the case draws nothing inside the rectangle\n", esc, what);
    ok(!exact || wrong == 0, "esc %d %s: %d pixels inside differ from the unclipped text (%d inked of %d)\n",
       esc, what, wrong, ink, inside);
    ok(outside == 0, "esc %d %s: %d pixels inked outside the rectangle\n", esc, what, outside);
}

static void Compare(HDC hdc, int esc, const char *what, const RECT *prc, int x, int y, const INT *dx)
{
    CompareEx(hdc, esc, what, prc, x, y, dx, TRUE);
}

/* The inked box of the unclipped text */
static void InkBox(HDC hdc, int x, int y, RECT *box)
{
    int i;

    SetRect(box, SIZE_XY, SIZE_XY, 0, 0);
    Draw(hdc, 0, NULL, x, y, NULL);
    for (i = 0; i < SIZE_XY * SIZE_XY; i++)
    {
        if ((g_bits[i] & 0xffffff) == 0xffffff)
            continue;
        box->left = min(box->left, i % SIZE_XY);
        box->top = min(box->top, i / SIZE_XY);
        box->right = max(box->right, i % SIZE_XY + 1);
        box->bottom = max(box->bottom, i / SIZE_XY + 1);
    }
}

START_TEST(TextClipped)
{
    static const BYTE qualities[] = { NONANTIALIASED_QUALITY, ANTIALIASED_QUALITY, CLEARTYPE_QUALITY };
    /* the second glyph is put far to the right and the rest come back */
    static const INT dx[] = { 70, -62, 7, 7, 7, 7, 7, 7, 7, 7, 7 };
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), SIZE_XY, -SIZE_XY, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0);
    RECT all = { 0, 0, SIZE_XY, SIZE_XY }, box, rc;
    int q, esc, lines, cx, cy;

    ok(hbm != NULL, "no bitmap\n");
    if (!hbm)
    {
        DeleteDC(hdc);
        return;
    }
    SelectObject(hdc, hbm);
    SetBkMode(hdc, TRANSPARENT);

    for (q = 0; q < ARRAYSIZE(qualities); q++)
    for (lines = 0; lines < 2; lines++) /* without and with underline and strike-out */
    {
        for (esc = 0; esc < 3600; esc += 900)
        {
            HFONT font = CreateFontW(-12, 0, esc, esc, FW_NORMAL, FALSE, lines, lines, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, qualities[q], DEFAULT_PITCH,
                                     L"Tahoma");
            HGDIOBJ old = SelectObject(hdc, font);

            InkBox(hdc, 100, 100, &box);
            cx = (box.left + box.right) / 2;
            cy = (box.top + box.bottom) / 2;
            ok(box.right - box.left > 4 && box.bottom - box.top > 4, "esc %d: no text\n", esc);

            Compare(hdc, esc, "whole bitmap", &all, 100, 100, NULL);
            Compare(hdc, esc, "the ink box", &box, 100, 100, NULL);
            SetRect(&rc, cx, 0, SIZE_XY, SIZE_XY);
            Compare(hdc, esc, "left edge", &rc, 100, 100, NULL);
            SetRect(&rc, 0, 0, cx, SIZE_XY);
            Compare(hdc, esc, "right edge", &rc, 100, 100, NULL);
            SetRect(&rc, 0, cy, SIZE_XY, SIZE_XY);
            Compare(hdc, esc, "top edge", &rc, 100, 100, NULL);
            SetRect(&rc, 0, 0, SIZE_XY, cy);
            Compare(hdc, esc, "bottom edge", &rc, 100, 100, NULL);

            SelectObject(hdc, old);
            DeleteObject(font);
        }
    }

    {
        HFONT font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH,
                                 L"Tahoma");
        HGDIOBJ old = SelectObject(hdc, font);

        SetRect(&rc, 0, 0, 100, SIZE_XY);
        Compare(hdc, 0, "a glyph back inside after one outside", &rc, 40, 100, dx);
        SelectObject(hdc, old);
        DeleteObject(font);
    }

    /* lines at an angle that is no multiple of 90 degrees */
    {
        HFONT font = CreateFontW(-12, 0, 300, 300, FW_NORMAL, FALSE, TRUE, TRUE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH,
                                 L"Tahoma");
        HGDIOBJ old = SelectObject(hdc, font);

        SetRect(&rc, 110, 80, 130, 100);
        CompareEx(hdc, 300, "lines cut on all sides", &rc, 100, 100, NULL, FALSE);
        SelectObject(hdc, old);
        DeleteObject(font);
    }

    /* rectangles that are not ordered, as passed or once mapped to pixels */
    {
        HFONT font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, TRUE, TRUE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH,
                                 L"Tahoma");
        HGDIOBJ old = SelectObject(hdc, font);

        SetRect(&rc, 130, 110, 110, 104);
        Compare(hdc, 0, "rectangle not ordered", &rc, 100, 100, NULL);

        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1, 1, NULL);
        SetViewportExtEx(hdc, 1, -1, NULL);
        SetViewportOrgEx(hdc, 0, SIZE_XY, NULL);
        SetRect(&rc, 110, SIZE_XY - 112, 130, SIZE_XY - 104);
        Compare(hdc, 0, "y axis upwards", &rc, 100, SIZE_XY - 100, NULL);
        SetViewportOrgEx(hdc, 0, 0, NULL);
        SetMapMode(hdc, MM_TEXT);

        SetLayout(hdc, LAYOUT_RTL);
        /* a rectangle in the middle of where the text lands, given in logical units */
        InkBox(hdc, 100, 100, &box);
        cx = (box.left + box.right) / 2;
        cy = (box.top + box.bottom) / 2;
        SetRect(&rc, cx - 10, cy - 4, cx + 10, cy + 4);
        DPtoLP(hdc, (POINT *)&rc, 2);
        /* Windows 10 differs from the unclipped text in one column here, so only the outside is checked */
        CompareEx(hdc, 0, "right to left layout", &rc, 100, 100, NULL, FALSE);
        SetLayout(hdc, 0);

        SelectObject(hdc, old);
        DeleteObject(font);
    }

    DeleteObject(hbm);
    DeleteDC(hdc);
}
