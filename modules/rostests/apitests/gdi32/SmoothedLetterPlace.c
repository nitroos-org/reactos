/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where the ink of ClearType letters lies when the width comes from a small bitmap of the font
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The places were read on Windows 10 (19045): the middle of the ink, in tenths of a third of a pixel from the start of the
 * letter.
 */

#include "precomp.h"

#define BM_WIDTH 60
#define BM_HEIGHT 24
#define ORIGIN_X 10
#define TOLERANCE 17

static const struct
{
    INT Height, Weight;
    WCHAR Letter;
    INT Place;
} s_Letters[] =
{
    { 12, 400, 'T', 128 }, { 12, 400, 'o', 100 }, { 12, 400, 'c', 83 }, { 12, 400, 'l', 35 }, { 12, 400, 's', 74 },
    { 12, 400, 'e', 101 }, { 12, 400, 'h', 84 }, { 12, 400, 'w', 147 }, { 12, 400, 'i', 35 }, { 12, 400, 'n', 93 },
    { 13, 400, 'o', 100 }, { 13, 400, 'c', 85 }, { 13, 400, 'e', 98 }, { 13, 400, 'h', 91 }, { 13, 400, 'n', 100 },
    { 15, 400, 'o', 116 }, { 15, 400, 'c', 99 }, { 15, 400, 'l', 37 }, { 15, 400, 'e', 112 }, { 15, 400, 'i', 37 },
    { 16, 400, 'o', 130 }, { 16, 400, 'c', 94 }, { 16, 400, 'l', 48 }, { 16, 400, 'i', 48 }, { 16, 400, 'n', 119 },
    { 9, 700, 'r', 71 }, { 9, 700, 'E', 77 }, { 9, 700, 'a', 88 }, { 9, 700, 'l', 38 }, { 9, 700, 's', 72 },
    { 12, 700, 'I', 75 }, { 12, 700, 'n', 113 }, { 12, 700, 'm', 158 }, { 12, 700, 'i', 45 }, { 12, 700, 'l', 45 },
    { 13, 700, 'I', 79 }, { 13, 700, 'm', 162 }, { 13, 700, 'a', 120 }, { 13, 700, 'i', 48 }, { 13, 700, 'l', 50 },
};

static VOID TestLetter(HDC hDC, const DWORD *pBits, UINT Index, BYTE Quality)
{
    INT Height = s_Letters[Index].Height, Weight = s_Letters[Index].Weight, x, y, Third;
    LONGLONG Sum = 0, Weighted = 0;
    HGDIOBJ hOld = SelectObject(hDC, CreateFontW(-Height, 0, 0, 0, Weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, Quality, DEFAULT_PITCH, L"Tahoma"));
    WCHAR szFace[LF_FACESIZE] = L"";
    INT Place;

    GetTextFaceW(hDC, ARRAYSIZE(szFace), szFace);
    if (lstrcmpiW(szFace, L"Tahoma") != 0)
    {
        skip("Tahoma is not available\n");
        DeleteObject(SelectObject(hDC, hOld));
        return;
    }

    PatBlt(hDC, 0, 0, BM_WIDTH, BM_HEIGHT, WHITENESS);
    ok(TextOutW(hDC, ORIGIN_X, 2, &s_Letters[Index].Letter, 1), "TextOutW failed\n");
    GdiFlush();

    for (y = 0; y < BM_HEIGHT; y++)
    {
        for (x = 0; x < BM_WIDTH; x++)
        {
            for (Third = 0; Third < 3; Third++)
            {
                /* red, green, blue from left to right */
                INT Dark = 255 - ((pBits[y * BM_WIDTH + x] >> (16 - 8 * Third)) & 0xFF);

                Sum += Dark;
                Weighted += Dark * ((x - ORIGIN_X) * 3 + Third);
            }
        }
    }
    ok(Sum != 0, "size %d weight %d '%c': nothing drawn\n", Height, Weight, s_Letters[Index].Letter);
    if (Sum != 0)
    {
        Place = (INT)(Weighted * 10 / Sum);
        ok(abs(Place - s_Letters[Index].Place) <= TOLERANCE, "size %d weight %d quality %u '%c': middle at %d, expected %d\n",
           Height, Weight, Quality, s_Letters[Index].Letter, Place, s_Letters[Index].Place);
    }
    DeleteObject(SelectObject(hDC, hOld));
}

START_TEST(SmoothedLetterPlace)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), BM_WIDTH, -BM_HEIGHT, 1, 32, BI_RGB } };
    HDC hDC = CreateCompatibleDC(NULL);
    PVOID pBits = NULL;
    HBITMAP hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
    HGDIOBJ hOldBitmap;
    UINT i;

    ok(hBitmap != NULL, "CreateDIBSection failed\n");
    if (hBitmap)
    {
        hOldBitmap = SelectObject(hDC, hBitmap);
        for (i = 0; i < ARRAYSIZE(s_Letters); i++)
            TestLetter(hDC, pBits, i, CLEARTYPE_QUALITY);
        SelectObject(hDC, hOldBitmap);
        DeleteObject(hBitmap);
    }
    DeleteDC(hDC);
}
