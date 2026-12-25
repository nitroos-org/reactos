/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The pixels of filled ellipses without a pen and with a one pixel pen
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The numbers were measured on Windows 10 (64 bit and 32 bit the same). Pen and brush draw with R2_XORPEN on black, so
 * the pixels that the fill and the outline both cover are told from the others, and a pixel of the outline that is drawn
 * twice (6 x 6 and 40 x 40 have some) is not set. The hash is FNV-1a over all pixels.
 */

#include "precomp.h"

#define BITMAP_SIZE 340
#define LEFT        5
#define TOP         4

typedef struct
{
    INT Width, Height;
    INT NoPenInside;
    DWORD NoPenHash;
    INT Inside, Outline, Both;  /* With the pen */
    DWORD Hash;
} ELLIPSE;

static const ELLIPSE g_Ellipses[] =
{
    { 3, 3, 0, 0xe9cdcf05, 1, 3, 1, 0xd9fd3307 },
    { 4, 4, 5, 0x2764c24e, 4, 8, 0, 0x9516b891 },
    { 5, 5, 12, 0xbfee95b9, 9, 11, 1, 0x5b6094f1 },
    { 6, 6, 13, 0x0ff680b4, 16, 8, 0, 0x59bb4c75 },
    { 7, 7, 24, 0xf0cf55cd, 21, 11, 5, 0x1bba16fb },
    { 8, 8, 29, 0x97fbc522, 24, 12, 8, 0x1a1bb1f5 },
    { 10, 10, 51, 0xda6c8038, 44, 16, 8, 0x7d06ba09 },
    { 11, 9, 48, 0x77299875, 43, 13, 11, 0xad97da3b },
    { 12, 12, 79, 0x839294be, 72, 24, 8, 0xbf69a645 },
    { 14, 14, 121, 0xd57ac424, 118, 30, 6, 0x298c0671 },
    { 16, 16, 161, 0xe5089b02, 156, 28, 16, 0x280644f9 },
    { 18, 18, 213, 0x1e34b0b8, 200, 32, 16, 0x1366178d },
    { 20, 20, 261, 0xc243c20e, 248, 24, 28, 0x08675311 },
    { 24, 24, 385, 0xc9ff13ea, 372, 28, 36, 0xcb43584d },
    { 28, 28, 537, 0xeea50d0e, 516, 32, 44, 0x00ae8135 },
    { 32, 32, 717, 0x1f2fc8d2, 688, 44, 44, 0xc6079dc9 },
    { 36, 36, 913, 0xf900952e, 880, 44, 56, 0xebe2c8fd },
    { 40, 40, 1145, 0xaa71df1a, 1118, 66, 42, 0x07758e8d },
    { 48, 48, 1661, 0xfe2df9f2, 1628, 76, 56, 0x17a3c461 },
    { 55, 36, 1410, 0xf31d03c7, 1390, 62, 64, 0xd89fe695 },
    { 56, 37, 1492, 0x6197f4e5, 1470, 89, 41, 0xc546c9b2 },
    { 56, 56, 2297, 0x5398609a, 2276, 108, 48, 0x61e413a1 },
    { 64, 64, 3053, 0x26641b8a, 3008, 94, 86, 0xff0c6e11 },
    { 72, 72, 3881, 0xabadd482, 3844, 120, 80, 0x47c4db41 },
    { 80, 80, 4817, 0x92e7354a, 4760, 112, 112, 0xc5f3fb3d },
    { 96, 96, 6969, 0xc54277b2, 6916, 144, 124, 0x73756735 },
    { 112, 112, 9533, 0x004b2286, 9456, 158, 154, 0x8f95cfa9 },
    { 128, 128, 12485, 0x49512d7a, 12408, 184, 176, 0xa4e83e9d },
    { 160, 160, 19607, 0x26d97b72, 19512, 240, 208, 0xa6d070fd },
    { 192, 192, 28349, 0xc4d5d622, 28260, 310, 230, 0x70d570e5 },
    { 224, 224, 38753, 0x1cbcd2fa, 38616, 340, 292, 0x3a6dd659 },
    { 256, 256, 50760, 0xdaf879a5, 50596, 380, 340, 0x230b478d },
    { 320, 320, 79567, 0x464fb412, 79360, 452, 452, 0x38f70191 },
    { 100, 10, 663, 0xe37c0fde, 604, 134, 64, 0x72846009 },
    { 10, 100, 663, 0xd34c7e10, 604, 130, 68, 0x99d08765 },
    { 300, 20, 4347, 0xb084282e, 4160, 376, 224, 0x41e9b415 },
    { 33, 21, 476, 0x22bde669, 449, 35, 41, 0xcc577ac5 },
};

typedef struct
{
    INT Width, Height;
    INT NoPenInside;
    INT Inside, Outline;        /* With the pen, that is drawn over the inside */
} ADVANCED;

static const ADVANCED g_Advanced[] =
{
    { 2, 2, 5, 1, 4 },
    { 3, 3, 12, 4, 8 },
    { 4, 4, 13, 9, 12 },
    { 5, 5, 24, 12, 12 },
    { 6, 6, 29, 21, 16 },
    { 7, 7, 44, 24, 20 },
};

static VOID Draw(HDC hdc, const DWORD *Bits, INT Width, INT Height, HGDIOBJ hPen, INT Count[4], DWORD *Hash)
{
    HGDIOBJ hOldPen = SelectObject(hdc, hPen);
    INT i;

    PatBlt(hdc, 0, 0, BITMAP_SIZE, BITMAP_SIZE, BLACKNESS);
    ok(Ellipse(hdc, LEFT, TOP, LEFT + Width, TOP + Height), "%d x %d: Ellipse failed\n", Width, Height);
    GdiFlush();
    SelectObject(hdc, hOldPen);

    ZeroMemory(Count, 4 * sizeof(Count[0]));
    *Hash = 2166136261u;
    for (i = 0; i < BITMAP_SIZE * BITMAP_SIZE; i++)
    {
        *Hash = (*Hash ^ Bits[i]) * 16777619u;
        Count[((Bits[i] & 0xFF) != 0) + 2 * ((Bits[i] & 0xFF0000) != 0)]++;
    }
}

START_TEST(EllipseFilled)
{
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), BITMAP_SIZE, -BITMAP_SIZE, 1, 32, BI_RGB } };
    HDC hdc = CreateCompatibleDC(NULL);
    DWORD *Bits = NULL;
    HBITMAP hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, (VOID **)&Bits, NULL, 0);
    HBRUSH hBrush = CreateSolidBrush(RGB(0, 0, 255));
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(255, 0, 0));
    HGDIOBJ hOldBitmap, hOldBrush;
    UINT i;

    if (!hdc || !hBitmap || !hBrush || !hPen)
    {
        skip("No bitmap, brush or pen\n");
        goto Cleanup;
    }
    hOldBitmap = SelectObject(hdc, hBitmap);
    hOldBrush = SelectObject(hdc, hBrush);
    SetROP2(hdc, R2_XORPEN);

    for (i = 0; i < _countof(g_Ellipses); i++)
    {
        const ELLIPSE *Expected = &g_Ellipses[i];
        INT Count[4];
        DWORD Hash;

        Draw(hdc, Bits, Expected->Width, Expected->Height, GetStockObject(NULL_PEN), Count, &Hash);
        ok(Count[1] == Expected->NoPenInside && Count[2] == 0 && Count[3] == 0,
           "%d x %d, no pen: %d pixels inside, expected %d\n", Expected->Width, Expected->Height, Count[1], Expected->NoPenInside);
        ok(Hash == Expected->NoPenHash, "%d x %d, no pen: other pixels, hash 0x%08lx, expected 0x%08lx\n",
           Expected->Width, Expected->Height, Hash, Expected->NoPenHash);

        Draw(hdc, Bits, Expected->Width, Expected->Height, hPen, Count, &Hash);
        ok(Count[1] == Expected->Inside && Count[2] == Expected->Outline && Count[3] == Expected->Both,
           "%d x %d, pen: %d inside, %d outline, %d both, expected %d, %d, %d\n", Expected->Width, Expected->Height,
           Count[1], Count[2], Count[3], Expected->Inside, Expected->Outline, Expected->Both);
        ok(Hash == Expected->Hash, "%d x %d, pen: other pixels, hash 0x%08lx, expected 0x%08lx\n",
           Expected->Width, Expected->Height, Hash, Expected->Hash);
    }

    /* The box is one pixel larger in GM_ADVANCED, and the inside without a pen one more */
    SetROP2(hdc, R2_COPYPEN);
    for (i = 0; i < _countof(g_Advanced); i++)
    {
        const ADVANCED *Expected = &g_Advanced[i];
        INT Count[4];
        DWORD Hash, SameHash;

        ok(SetGraphicsMode(hdc, GM_ADVANCED) != 0, "SetGraphicsMode failed\n");
        Draw(hdc, Bits, Expected->Width, Expected->Height, GetStockObject(NULL_PEN), Count, &Hash);
        ok(Count[1] == Expected->NoPenInside && Count[2] == 0, "%d x %d, advanced, no pen: %d pixels inside, expected %d\n",
           Expected->Width, Expected->Height, Count[1], Expected->NoPenInside);
        ok(SetGraphicsMode(hdc, GM_COMPATIBLE) != 0, "SetGraphicsMode failed\n");
        Draw(hdc, Bits, Expected->Width + 2, Expected->Height + 2, GetStockObject(NULL_PEN), Count, &SameHash);
        ok(Hash == SameHash, "%d x %d, advanced, no pen: other pixels than %d x %d\n",
           Expected->Width, Expected->Height, Expected->Width + 2, Expected->Height + 2);

        SetGraphicsMode(hdc, GM_ADVANCED);
        Draw(hdc, Bits, Expected->Width, Expected->Height, hPen, Count, &Hash);
        ok(Count[1] == Expected->Inside && Count[2] == Expected->Outline,
           "%d x %d, advanced, pen: %d inside, %d outline, expected %d, %d\n", Expected->Width, Expected->Height,
           Count[1], Count[2], Expected->Inside, Expected->Outline);
        SetGraphicsMode(hdc, GM_COMPATIBLE);
        Draw(hdc, Bits, Expected->Width + 1, Expected->Height + 1, hPen, Count, &SameHash);
        ok(Hash == SameHash, "%d x %d, advanced, pen: other pixels than %d x %d\n",
           Expected->Width, Expected->Height, Expected->Width + 1, Expected->Height + 1);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldBitmap);

Cleanup:
    if (hPen) DeleteObject(hPen);
    if (hBrush) DeleteObject(hBrush);
    if (hBitmap) DeleteObject(hBitmap);
    if (hdc) DeleteDC(hdc);
}
