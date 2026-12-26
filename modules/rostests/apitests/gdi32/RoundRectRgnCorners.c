/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the corner shape of CreateRoundRectRgn regions for common corner sizes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* Pixels missing at either end of the rows from the top and from the bottom, as measured on Windows 10 */
static const struct
{
    int Ellipse;
    int Rows;
    BYTE Cut[7];
} Corners[] =
{
    {  6, 3, { 3, 1, 1 } },
    {  9, 4, { 4, 2, 1, 1 } },
    { 16, 7, { 7, 4, 3, 2, 1, 1, 1 } }
};

static const struct
{
    int Corner;
    int Left, Top, Width, Height;
} Regions[] =
{
    { 0, 0, 0, 29, 29 }, { 0, 0, 0, 30, 30 }, { 0, 0, 0, 29, 400 }, { 0, 0, 0, 400, 29 },
    { 0, 0, 0, 40, 30 }, { 0, 0, 0, 4096, 400 }, { 0, 0, 0, 400, 4096 }, { 0, 1000, 700, 100, 80 },
    { 1, 0, 0, 44, 44 }, { 1, 0, 0, 45, 45 }, { 1, 0, 0, 44, 400 }, { 1, 0, 0, 400, 44 },
    { 1, 0, 0, 100, 80 }, { 1, 0, 0, 1080, 654 }, { 1, 0, 0, 4096, 400 }, { 1, -1000, -700, 100, 80 },
    { 2, 0, 0, 55, 55 }, { 2, 0, 0, 56, 56 }, { 2, 0, 0, 55, 400 }, { 2, 0, 0, 400, 55 },
    { 2, 0, 0, 100, 80 }, { 2, 0, 0, 1081, 655 }, { 2, 0, 0, 400, 4096 }, { 2, -5, -9, 100, 80 }
};

/* Number of pixels of one row of the region, and the first and last of them */
static int
RowOfRegion(const RGNDATA *Data, int y, int *First, int *Last)
{
    const RECT *Rects = (const RECT *)Data->Buffer;
    int Count = 0;
    DWORD i;

    for (i = 0; i < Data->rdh.nCount; i++)
    {
        if (y < Rects[i].top || y >= Rects[i].bottom)
            continue;
        if (Count == 0 || Rects[i].left < *First)
            *First = Rects[i].left;
        if (Count == 0 || Rects[i].right - 1 > *Last)
            *Last = Rects[i].right - 1;
        Count += Rects[i].right - Rects[i].left;
    }

    return Count;
}

static void
CheckRegion(int Corner, int Left, int Top, int Width, int Height)
{
    const int Ellipse = Corners[Corner].Ellipse;
    /* The region leaves out the right column and the bottom row of the rectangle */
    const int Right = Left + Width - 1, Bottom = Top + Height - 1;
    int y, Count, First, Last, WrongRows = 0;
    RGNDATA *Data;
    DWORD Size;
    HRGN Region;
    RECT Box;

    Region = CreateRoundRectRgn(Left, Top, Left + Width, Top + Height, Ellipse, Ellipse);
    ok(Region != NULL, "CreateRoundRectRgn failed\n");
    if (!Region)
        return;

    GetRgnBox(Region, &Box);
    ok(Box.left == Left && Box.top == Top && Box.right == Right && Box.bottom == Bottom,
       "%dx%d e=%d: box (%ld,%ld)-(%ld,%ld)\n", Width, Height, Ellipse, Box.left, Box.top, Box.right, Box.bottom);

    Size = GetRegionData(Region, 0, NULL);
    Data = HeapAlloc(GetProcessHeap(), 0, Size);
    if (Data && GetRegionData(Region, Size, Data))
    {
        for (y = Top; y < Bottom; y++)
        {
            int FromTop = y - Top, FromBottom = Bottom - 1 - y, Cut = 0;

            if (FromTop < Corners[Corner].Rows)
                Cut = Corners[Corner].Cut[FromTop];
            else if (FromBottom < Corners[Corner].Rows)
                Cut = Corners[Corner].Cut[FromBottom];

            First = Last = 0;
            Count = RowOfRegion(Data, y, &First, &Last);
            if (First != Left + Cut || Last != Right - 1 - Cut || Count != Right - Left - 2 * Cut)
            {
                if (!WrongRows++)
                {
                    ok(0, "%dx%d e=%d, row %d: %d pixels from %d to %d, expected %d to %d\n",
                       Width, Height, Ellipse, FromTop, Count, First - Left, Last - Left,
                       Cut, Width - 2 - Cut);
                }
            }
        }
        ok(WrongRows == 0, "%dx%d e=%d at %d,%d: %d wrong rows\n", Width, Height, Ellipse, Left, Top, WrongRows);
    }
    else
    {
        ok(0, "%dx%d e=%d: no region data\n", Width, Height, Ellipse);
    }

    if (Data)
        HeapFree(GetProcessHeap(), 0, Data);
    DeleteObject(Region);
}

START_TEST(RoundRectRgnCorners)
{
    int i;

    for (i = 0; i < _countof(Regions); i++)
    {
        CheckRegion(Regions[i].Corner, Regions[i].Left, Regions[i].Top,
                    Regions[i].Width, Regions[i].Height);
    }
}
