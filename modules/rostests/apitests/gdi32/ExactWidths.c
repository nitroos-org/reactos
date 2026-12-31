/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The widths of a font whose outlines have no programs that fit them to the pixels
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The numbers were read on Windows 10 (19045): a character is as wide as its exact width, rounded. Every glyph of the font
 * is one box.
 */

#include "precomp.h"

#define CHAR_COUNT 6
static const WCHAR s_Chars[CHAR_COUNT] = { 'H', 'a', 'g', 'i', ' ', 0x310 };

static const struct
{
    INT Height, Widths[CHAR_COUNT];
} s_Samples[] =
{
    { 7, { 4, 3, 3, 2, 2, 0 } },
    { 9, { 6, 4, 4, 2, 2, 0 } },
    { 11, { 7, 5, 5, 3, 3, 0 } },
    { 13, { 8, 6, 6, 3, 3, 0 } },
    { 15, { 10, 7, 7, 3, 4, 0 } },
    { 16, { 10, 8, 8, 4, 4, 0 } },
    { 20, { 13, 10, 10, 5, 5, 0 } },
    { 32, { 20, 16, 15, 7, 8, 0 } },
    { 40, { 26, 20, 19, 9, 10, 0 } },
    { 52, { 33, 26, 25, 12, 13, 0 } },
    { 72, { 46, 36, 35, 17, 18, 0 } },
    { 101, { 65, 50, 49, 23, 26, 0 } },
    { 151, { 97, 74, 73, 35, 38, 0 } },
};

static HANDLE LoadPlainFont(void)
{
    HMODULE hModule = GetModuleHandleW(NULL);
    HRSRC hResource = FindResourceA(hModule, "BoxGlyphs.ttf", MAKEINTRESOURCEA(10)); /* RT_RCDATA */
    HGLOBAL hData = hResource ? LoadResource(hModule, hResource) : NULL;
    DWORD cFonts = 0;

    return hData ? AddFontMemResourceEx(LockResource(hData), SizeofResource(hModule, hResource), NULL, &cFonts) : NULL;
}

static HGDIOBJ SelectPlainFont(HDC hDC, INT Height, INT Angle, BYTE Quality)
{
    return SelectObject(hDC, CreateFontA(-Height, 0, Angle, Angle, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, Quality, DEFAULT_PITCH, "Box Glyphs"));
}

static VOID TestWidths(HDC hDC, INT Height, const INT *pWidths, BYTE Quality)
{
    static const MAT2 Identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    HGDIOBJ hOld = SelectPlainFont(hDC, Height, 0, Quality);
    INT Steps[CHAR_COUNT], Width, Total;
    GLYPHMETRICS gm;
    POINT pt;
    SIZE Size;
    ABC abc;
    UINT i;

    memset(Steps, 0, sizeof(Steps));
    ok(GetTextExtentExPointW(hDC, s_Chars, CHAR_COUNT, 0, NULL, Steps, &Size), "GetTextExtentExPointW failed\n");

    for (i = 0, Total = 0; i < CHAR_COUNT; i++)
    {
        Width = -1;
        GetCharWidth32W(hDC, s_Chars[i], s_Chars[i], &Width);
        ok(Width == pWidths[i], "%d quality %u, U+%04X: the width is %d, expected %d\n",
           Height, Quality, s_Chars[i], Width, pWidths[i]);

        memset(&abc, 0, sizeof(abc));
        GetCharABCWidthsW(hDC, s_Chars[i], s_Chars[i], &abc);
        Width = abc.abcA + (INT)abc.abcB + abc.abcC;
        ok(Width == pWidths[i], "%d quality %u, U+%04X: A + B + C is %d, expected %d\n",
           Height, Quality, s_Chars[i], Width, pWidths[i]);

        memset(&gm, 0, sizeof(gm));
        GetGlyphOutlineW(hDC, s_Chars[i], GGO_METRICS, &gm, 0, NULL, &Identity);
        ok(gm.gmCellIncX == pWidths[i], "%d quality %u, U+%04X: the cell is %d wide, expected %d\n",
           Height, Quality, s_Chars[i], gm.gmCellIncX, pWidths[i]);

        /* Up to the space, which a combining mark follows here */
        Total += pWidths[i];
        if (i < 4)
        {
            ok(Steps[i] == Total, "%d quality %u: the extent of %u characters is %d, expected %d\n",
               Height, Quality, i + 1, Steps[i], Total);

            SetTextAlign(hDC, TA_UPDATECP);
            MoveToEx(hDC, 0, 0, NULL);
            TextOutW(hDC, 0, 0, s_Chars, i + 1);
            GetCurrentPositionEx(hDC, &pt);
            SetTextAlign(hDC, 0);
            ok(pt.x == Total && pt.y == 0, "%d quality %u: %u characters were drawn to %ld,%ld, expected %d,0\n",
               Height, Quality, i + 1, pt.x, pt.y, Total);
        }
    }
    DeleteObject(SelectObject(hDC, hOld));
}

/* Text turned by a multiple of 90 degrees has the same widths */
static VOID TestTurned(HDC hDC, INT Height, const INT *pWidths)
{
    static const struct
    {
        INT Angle, dx, dy;
    } Turns[] = { { 900, 0, -1 }, { 1800, -1, 0 }, { 2700, 0, 1 } };
    INT Total = pWidths[0] + pWidths[1] + pWidths[2] + pWidths[3];
    HGDIOBJ hOld;
    POINT pt;
    UINT i;

    for (i = 0; i < ARRAYSIZE(Turns); i++)
    {
        hOld = SelectPlainFont(hDC, Height, Turns[i].Angle, ANTIALIASED_QUALITY);
        SetTextAlign(hDC, TA_UPDATECP);
        MoveToEx(hDC, 100, 100, NULL);
        TextOutW(hDC, 0, 0, s_Chars, 4);
        GetCurrentPositionEx(hDC, &pt);
        SetTextAlign(hDC, 0);
        ok(pt.x == 100 + Turns[i].dx * Total && pt.y == 100 + Turns[i].dy * Total,
           "%d turned by %d: drawn to %ld,%ld, expected %d,%d\n", Height, Turns[i].Angle, pt.x, pt.y,
           100 + Turns[i].dx * Total, 100 + Turns[i].dy * Total);
        DeleteObject(SelectObject(hDC, hOld));
    }
}

/* At 9 pixels the 'i' is thinner than a pixel and lies between the centres of two. It has ink in one column all the same */
static VOID TestThinStroke(HDC hDC)
{
    HGDIOBJ hOld = SelectPlainFont(hDC, 9, 0, NONANTIALIASED_QUALITY);
    INT x, y, First = -1, Last = -1;
    ABC abc;

    memset(&abc, 0, sizeof(abc));
    ok(GetCharABCWidthsW(hDC, 'i', 'i', &abc), "GetCharABCWidthsW failed\n");
    ok(abc.abcA == 1 && abc.abcB == 1 && abc.abcC == 0, "The box is %d/%u/%d, expected 1/1/0\n",
       abc.abcA, abc.abcB, abc.abcC);

    PatBlt(hDC, 0, 0, 30, 30, WHITENESS);
    TextOutW(hDC, 10, 10, L"i", 1);
    for (y = 0; y < 30; y++)
    {
        for (x = 0; x < 30; x++)
        {
            if (GetPixel(hDC, x, y) == RGB(255, 255, 255))
                continue;
            if (First < 0 || x < First)
                First = x;
            Last = max(Last, x);
        }
    }
    ok(First == 11 && Last == 11, "The ink is in columns %d to %d, expected 11 to 11\n", First, Last);
    DeleteObject(SelectObject(hDC, hOld));
}

START_TEST(ExactWidths)
{
    static const BYTE Qualities[] = { DEFAULT_QUALITY, NONANTIALIASED_QUALITY, ANTIALIASED_QUALITY, CLEARTYPE_QUALITY };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 400, -200, 1, 32, BI_RGB } };
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    HANDLE hFont;
    PVOID pvBits;
    UINT i, q;
    HDC hDC;

    hFont = LoadPlainFont();
    ok(hFont != NULL, "The font did not load\n");
    if (!hFont)
        return;

    hDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    ok(hBitmap != NULL, "No bitmap\n");
    if (hBitmap)
    {
        hOld = SelectObject(hDC, hBitmap);
        for (i = 0; i < ARRAYSIZE(s_Samples); i++)
        {
            for (q = 0; q < ARRAYSIZE(Qualities); q++)
                TestWidths(hDC, s_Samples[i].Height, s_Samples[i].Widths, Qualities[q]);
        }
        /* The turns were measured at these sizes */
        for (i = 0; i < ARRAYSIZE(s_Samples); i++)
        {
            if (s_Samples[i].Height == 11 || s_Samples[i].Height == 20)
                TestTurned(hDC, s_Samples[i].Height, s_Samples[i].Widths);
        }
        TestThinStroke(hDC);
        SelectObject(hDC, hOld);
        DeleteObject(hBitmap);
    }
    DeleteDC(hDC);
    RemoveFontMemResourceEx(hFont);
}
