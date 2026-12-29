/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the pictures of DrawEdge with BF_DIAGONAL, also in scaled DCs and metafiles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: every picture here. A letter is a system colour: f the face, h the highlight, s the shadow,
 * d the dark shadow and l the light colour of buttons; a point is a pixel that stays as it was.
 */

#include "precomp.h"

#define EDGE 40
#define BACKGROUND RGB(255, 0, 255)

static HDC s_hdc;
static DWORD *s_bits;

static const struct { const char *Name; UINT Flags; } s_Directions[] =
{
    { "to top right", BF_DIAGONAL_ENDTOPRIGHT },
    { "to top left", BF_DIAGONAL_ENDTOPLEFT },
    { "to bottom left", BF_DIAGONAL_ENDBOTTOMLEFT },
    { "to bottom right", BF_DIAGONAL_ENDBOTTOMRIGHT },
    { "no side", BF_DIAGONAL },
};

/* 34 x 15, EDGE_RAISED, for each direction */
static const char *const s_WideTwo[][15] =
{
    {
        "............................ll....",
        "..........................llhh....",
        "........................llhhffffff",
        "......................llhhffffffff",
        "....................llhhffffffffff",
        "..................llhhffffffffffff",
        "................llhhffffffffffffff",
        "..............llhhffffffffffffffff",
        "............llhhffffffffffffffffff",
        "..........llhhffffffffffffffffffff",
        "........llhhffffffffffffffffffffff",
        "......llhhffffffffffffffffffffffff",
        "....llhhffffffffffffffffffffffffff",
        "..llhhffffffffffffffffffffffffffff",
        "llhhffffffffffffffffffffffffffffff",
    },
    {
        "llhhffffffffffffffffffffffffffffff",
        "..llhhffffffffffffffffffffffffffff",
        "....llhhffffffffffffffffffffffffff",
        "......llhhffffffffffffffffffffffff",
        "........llhhffffffffffffffffffffff",
        "..........llhhffffffffffffffffffff",
        "............llhhffffffffffffffffff",
        "..............llhhffffffffffffffff",
        "................llhhffffffffffffff",
        "..................llhhffffffffffff",
        "....................llhhffffffffff",
        "......................llhhffffffff",
        "........................llhhffffff",
        "..........................llhh....",
        "............................ll....",
    },
    {
        "ffffffffffffffffffffffffffssdd....",
        "ffffffffffffffffffffffffssdd......",
        "ffffffffffffffffffffffssdd........",
        "ffffffffffffffffffffssdd..........",
        "ffffffffffffffffffssdd............",
        "ffffffffffffffffssdd..............",
        "ffffffffffffffssdd................",
        "ffffffffffffssdd..................",
        "ffffffffffssdd....................",
        "ffffffffssdd......................",
        "ffffffssdd........................",
        "ffffssdd..........................",
        "ffssdd............................",
        "ssdd..............................",
        "dd................................",
    },
    {
        "dd................................",
        "ssdd..............................",
        "ffssdd............................",
        "ffffssdd..........................",
        "ffffffssdd........................",
        "ffffffffssdd......................",
        "ffffffffffssdd....................",
        "ffffffffffffssdd..................",
        "ffffffffffffffssdd................",
        "ffffffffffffffffssdd..............",
        "ffffffffffffffffffssdd............",
        "ffffffffffffffffffffssdd..........",
        "ffffffffffffffffffffffssdd........",
        "ffffffffffffffffffffffffssdd......",
        "ffffffffffffffffffffffffffssdd....",
    },
    {
        "ffffffffffffffffffffffffffhhll....",
        "ffffffffffffffffffffffffhhll......",
        "ffffffffffffffffffffffhhll........",
        "ffffffffffffffffffffhhll..........",
        "ffffffffffffffffffhhll............",
        "ffffffffffffffffhhll..............",
        "ffffffffffffffhhll................",
        "ffffffffffffhhll..................",
        "ffffffffffhhll....................",
        "ffffffffhhll......................",
        "ffffffhhll........................",
        "ffffhhll..........................",
        "ffhhll............................",
        "hhll..............................",
        "ll................................",
    },
};

/* 11 x 29, EDGE_RAISED, the five directions beside each other */
static const char *const s_TallTwo[] =
{
    "........... lhfffffffff fffffffff.. d.......... ...........",
    "........... lhfffffffff fffffffff.. d.......... ...........",
    "........... .lhffffffff fffffffff.. sd......... ...........",
    "........... .lhffffffff fffffffff.. sd......... ...........",
    "........... ..lhfffffff fffffffff.. fsd........ ...........",
    "........... ..lhfffffff fffffffff.. fsd........ ...........",
    "........... ...lhffffff fffffffff.. ffsd....... ...........",
    "..........l ...lhffffff fffffffffsd ffsd....... ........fhl",
    "..........l ....lhfffff fffffffffsd fffsd...... ........fhl",
    ".........lh ....lhfffff ffffffffsd. fffsd...... .......ffl.",
    ".........lh .....lhffff ffffffffsd. ffffsd..... .......ffl.",
    "........lhf .....lhffff fffffffsd.. ffffsd..... ......fff..",
    "........lhf ......lhfff fffffffsd.. fffffsd.... ......fff..",
    ".......lhff ......lhfff ffffffsd... fffffsd.... .....ffff..",
    ".......lhff .......lhff ffffffsd... ffffffsd... .....ffff..",
    "......lhfff .......lhff fffffsd.... ffffffsd... ....fffff..",
    "......lhfff ........lhf fffffsd.... fffffffsd.. ....fffff..",
    ".....lhffff ........lhf ffffsd..... fffffffsd.. ...ffffff..",
    ".....lhffff .........lh ffffsd..... ffffffffsd. ...ffffff..",
    "....lhfffff .........lh fffsd...... ffffffffsd. ..fffffff..",
    "....lhfffff ..........l fffsd...... fffffffffsd ..fffffff..",
    "...lhffffff ..........l ffsd....... fffffffffsd .ffffffff..",
    "...lhffffff ........... ffsd....... fffffffff.. .ffffffff..",
    "..lhfffffff ........... fsd........ fffffffff.. fffffffff..",
    "..lhfffffff ........... fsd........ fffffffff.. fffffffff..",
    ".lhffffffff ........... sd......... fffffffff.. hl.........",
    ".lhffffffff ........... sd......... fffffffff.. hl.........",
    "lhfffffffff ........... d.......... fffffffff.. l..........",
    "lhfffffffff ........... d.......... fffffffff.. l..........",
};

/* 34 x 15, BDR_RAISEDOUTER, for each direction */
static const char *const s_WideOne[][15] =
{
    {
        "............................ll....",
        "..........................llffffff",
        "........................llffffffff",
        "......................llffffffffff",
        "....................llffffffffffff",
        "..................llffffffffffffff",
        "................llffffffffffffffff",
        "..............llffffffffffffffffff",
        "............llffffffffffffffffffff",
        "..........llffffffffffffffffffffff",
        "........llffffffffffffffffffffffff",
        "......llffffffffffffffffffffffffff",
        "....llffffffffffffffffffffffffffff",
        "..llffffffffffffffffffffffffffffff",
        "llffffffffffffffffffffffffffffffff",
    },
    {
        "llffffffffffffffffffffffffffffffff",
        "..llffffffffffffffffffffffffffffff",
        "....llffffffffffffffffffffffffffff",
        "......llffffffffffffffffffffffffff",
        "........llffffffffffffffffffffffff",
        "..........llffffffffffffffffffffff",
        "............llffffffffffffffffffff",
        "..............llffffffffffffffffff",
        "................llffffffffffffffff",
        "..................llffffffffffffff",
        "....................llffffffffffff",
        "......................llffffffffff",
        "........................llffffffff",
        "..........................llffffff",
        "............................ll....",
    },
    {
        "ffffffffffffffffffffffffffffdd....",
        "ffffffffffffffffffffffffffdd......",
        "ffffffffffffffffffffffffdd........",
        "ffffffffffffffffffffffdd..........",
        "ffffffffffffffffffffdd............",
        "ffffffffffffffffffdd..............",
        "ffffffffffffffffdd................",
        "ffffffffffffffdd..................",
        "ffffffffffffdd....................",
        "ffffffffffdd......................",
        "ffffffffdd........................",
        "ffffffdd..........................",
        "ffffdd............................",
        "ffdd..............................",
        "dd................................",
    },
    {
        "dd................................",
        "ffdd..............................",
        "ffffdd............................",
        "ffffffdd..........................",
        "ffffffffdd........................",
        "ffffffffffdd......................",
        "ffffffffffffdd....................",
        "ffffffffffffffdd..................",
        "ffffffffffffffffdd................",
        "ffffffffffffffffffdd..............",
        "ffffffffffffffffffffdd............",
        "ffffffffffffffffffffffdd..........",
        "ffffffffffffffffffffffffdd........",
        "ffffffffffffffffffffffffffdd......",
        "ffffffffffffffffffffffffffffdd....",
    },
    {
        "ffffffffffffffffffffffffffffll....",
        "ffffffffffffffffffffffffffll......",
        "ffffffffffffffffffffffffll........",
        "ffffffffffffffffffffffll..........",
        "ffffffffffffffffffffll............",
        "ffffffffffffffffffll..............",
        "ffffffffffffffffll................",
        "ffffffffffffffll..................",
        "ffffffffffffll....................",
        "ffffffffffll......................",
        "ffffffffll........................",
        "ffffffll..........................",
        "ffffll............................",
        "ffll..............................",
        "ll................................",
    },
};

/* 11 x 29, BDR_RAISEDOUTER, the five directions beside each other */
static const char *const s_TallOne[] =
{
    "........... lffffffffff ffffffffff. d.......... ...........",
    "........... lffffffffff ffffffffff. d.......... ...........",
    "........... .lfffffffff ffffffffff. fd......... ...........",
    "........... .lfffffffff ffffffffff. fd......... ...........",
    "........... ..lffffffff ffffffffff. ffd........ ...........",
    "........... ..lffffffff ffffffffff. ffd........ ...........",
    "........... ...lfffffff ffffffffff. fffd....... ...........",
    "..........l ...lfffffff ffffffffffd fffd....... .........fl",
    "..........l ....lffffff ffffffffffd ffffd...... .........fl",
    ".........lf ....lffffff fffffffffd. ffffd...... ........ff.",
    ".........lf .....lfffff fffffffffd. fffffd..... ........ff.",
    "........lff .....lfffff ffffffffd.. fffffd..... .......fff.",
    "........lff ......lffff ffffffffd.. ffffffd.... .......fff.",
    ".......lfff ......lffff fffffffd... ffffffd.... ......ffff.",
    ".......lfff .......lfff fffffffd... fffffffd... ......ffff.",
    "......lffff .......lfff ffffffd.... fffffffd... .....fffff.",
    "......lffff ........lff ffffffd.... ffffffffd.. .....fffff.",
    ".....lfffff ........lff fffffd..... ffffffffd.. ....ffffff.",
    ".....lfffff .........lf fffffd..... fffffffffd. ....ffffff.",
    "....lffffff .........lf ffffd...... fffffffffd. ...fffffff.",
    "....lffffff ..........l ffffd...... ffffffffffd ...fffffff.",
    "...lfffffff ..........l fffd....... ffffffffffd ..ffffffff.",
    "...lfffffff ........... fffd....... ffffffffff. ..ffffffff.",
    "..lffffffff ........... ffd........ ffffffffff. .fffffffff.",
    "..lffffffff ........... ffd........ ffffffffff. .fffffffff.",
    ".lfffffffff ........... fd......... ffffffffff. ffffffffff.",
    ".lfffffffff ........... fd......... ffffffffff. ffffffffff.",
    "lffffffffff ........... d.......... ffffffffff. l..........",
    "lffffffffff ........... d.......... ffffffffff. l..........",
};

/* 9 x 9, EDGE_RAISED, for each direction */
static const char *const s_Square[][9] =
{
    {
        "........l",
        ".......lh",
        "......lhf",
        ".....lhff",
        "....lhfff",
        "...lhffff",
        "..lhfffff",
        ".lhffffff",
        "lhfffffff",
    },
    {
        "lhfffffff",
        ".lhffffff",
        "..lhfffff",
        "...lhffff",
        "....lhfff",
        ".....lhff",
        "......lhf",
        ".......lh",
        "........l",
    },
    {
        "fffffffsd",
        "ffffffsd.",
        "fffffsd..",
        "ffffsd...",
        "fffsd....",
        "ffsd.....",
        "fsd......",
        "sd.......",
        "d........",
    },
    {
        "d........",
        "sd.......",
        "fsd......",
        "ffsd.....",
        "fffsd....",
        "ffffsd...",
        "fffffsd..",
        "ffffffsd.",
        "fffffffsd",
    },
    {
        "fffffffhl",
        "ffffffhl.",
        "fffffhl..",
        "ffffhl...",
        "fffhl....",
        "ffhl.....",
        "fhl......",
        "hl.......",
        "l........",
    },
};

/* EDGE_SUNKEN has the pictures of EDGE_RAISED with other colours */
static char SunkenLetter(char letter)
{
    switch (letter)
    {
        case 'l': return 's';
        case 'h': return 'd';
        case 's': return 'l';
        case 'd': return 'h';
        default: return letter;
    }
}

static COLORREF LetterColor(char letter)
{
    switch (letter)
    {
        case 'f': return GetSysColor(COLOR_BTNFACE);
        case 'h': return GetSysColor(COLOR_BTNHIGHLIGHT);
        case 's': return GetSysColor(COLOR_BTNSHADOW);
        case 'd': return GetSysColor(COLOR_3DDKSHADOW);
        case 'l': return GetSysColor(COLOR_3DLIGHT);
        default: return BACKGROUND;
    }
}

static COLORREF PixelAt(int x, int y)
{
    DWORD pixel = s_bits[y * EDGE + x];

    return RGB((pixel >> 16) & 0xff, (pixel >> 8) & 0xff, pixel & 0xff);
}

static void Clear(void)
{
    RECT all = { 0, 0, EDGE, EDGE };
    HBRUSH brush = CreateSolidBrush(BACKGROUND);

    FillRect(s_hdc, &all, brush);
    DeleteObject(brush);
}

/* rows[y] + offset is the picture of the inside; everything around it stays as it was */
static void Compare(const char *name, UINT edge, int width, int height, const char *const *rows, int offset)
{
    int x, y, wrong = 0;
    char letter;

    GdiFlush();
    for (y = 0; y < EDGE; y++)
    {
        for (x = 0; x < EDGE; x++)
        {
            letter = '.';
            if (x >= 2 && x < 2 + width && y >= 2 && y < 2 + height)
                letter = rows[y - 2][offset + x - 2];
            if (edge == EDGE_SUNKEN)
                letter = SunkenLetter(letter);
            if (PixelAt(x, y) != LetterColor(letter))
                wrong++;
        }
    }
    ok(wrong == 0, "%s, edge %x, %d x %d: %d pixels are wrong\n", name, edge, width, height, wrong);
}

static void Test_Pictures(UINT edge, const char *const (*wide)[15], const char *const *tall)
{
    RECT rect;
    int i;

    for (i = 0; i < ARRAYSIZE(s_Directions); i++)
    {
        Clear();
        SetRect(&rect, 2, 2, 2 + 34, 2 + 15);
        ok(DrawEdge(s_hdc, &rect, edge, s_Directions[i].Flags | BF_MIDDLE), "%s failed\n", s_Directions[i].Name);
        Compare(s_Directions[i].Name, edge, 34, 15, wide[i], 0);

        Clear();
        SetRect(&rect, 2, 2, 2 + 11, 2 + 29);
        ok(DrawEdge(s_hdc, &rect, edge, s_Directions[i].Flags | BF_MIDDLE), "%s failed\n", s_Directions[i].Name);
        Compare(s_Directions[i].Name, edge, 11, 29, tall, i * 12);
    }
}

/* The square picture at 3,2, larger by the two factors, or upside down */
static void CompareSquare(const char *name, int direction, int scale_x, int scale_y, BOOL upside_down)
{
    int x, y, column, row, wrong = 0;
    char letter;

    GdiFlush();
    for (y = 0; y < EDGE; y++)
    {
        for (x = 0; x < EDGE; x++)
        {
            column = x / scale_x - 3;
            row = (upside_down ? 19 - y : y / scale_y) - 2;
            letter = '.';
            if (column >= 0 && column < 9 && row >= 0 && row < 9)
                letter = s_Square[direction][row][column];
            if (PixelAt(x, y) != LetterColor(letter))
                wrong++;
        }
    }
    ok(wrong == 0, "%s, %s: %d pixels are wrong\n", name, s_Directions[direction].Name, wrong);
}

/* The transform of the DC applies to the picture, its raster operation does not */
static void Test_Contexts(void)
{
    static const struct
    {
        const char *Name;
        int ScaleX, ScaleY;
        BOOL UpsideDown;
        int Rop;
    } s_Contexts[] =
    {
        { "plain", 1, 1, FALSE, R2_COPYPEN },
        { "twice as large", 2, 2, FALSE, R2_COPYPEN },
        { "three times as wide", 3, 1, FALSE, R2_COPYPEN },
        { "upside down", 1, 1, TRUE, R2_COPYPEN },
        { "R2_BLACK", 1, 1, FALSE, R2_BLACK },
        { "R2_NOT", 1, 1, FALSE, R2_NOT },
        { "R2_NOP", 1, 1, FALSE, R2_NOP },
    };
    RECT rect;
    int i, d, saved;

    for (i = 0; i < ARRAYSIZE(s_Contexts); i++)
    {
        for (d = 0; d < ARRAYSIZE(s_Directions); d++)
        {
            Clear();
            saved = SaveDC(s_hdc);
            SetMapMode(s_hdc, MM_ANISOTROPIC);
            SetViewportExtEx(s_hdc, s_Contexts[i].ScaleX, s_Contexts[i].UpsideDown ? -1 : s_Contexts[i].ScaleY, NULL);
            if (s_Contexts[i].UpsideDown)
                SetViewportOrgEx(s_hdc, 0, 20, NULL);
            SetROP2(s_hdc, s_Contexts[i].Rop);
            SetRect(&rect, 3, 2, 3 + 9, 2 + 9);
            ok(DrawEdge(s_hdc, &rect, EDGE_RAISED, s_Directions[d].Flags | BF_MIDDLE), "%s failed\n", s_Contexts[i].Name);
            ok(GetROP2(s_hdc) == s_Contexts[i].Rop, "%s: the raster operation is %d\n", s_Contexts[i].Name, GetROP2(s_hdc));
            RestoreDC(s_hdc, saved);
            CompareSquare(s_Contexts[i].Name, d, s_Contexts[i].ScaleX, s_Contexts[i].ScaleY, s_Contexts[i].UpsideDown);
        }
    }
}

/* Both kinds of metafiles play the same picture */
static void Test_Metafiles(void)
{
    HDC hdcMeta;
    HMETAFILE metafile;
    HENHMETAFILE enhanced;
    ENHMETAHEADER header;
    RECT rect;
    int d;

    for (d = 0; d < ARRAYSIZE(s_Directions); d++)
    {
        hdcMeta = CreateMetaFileW(NULL);
        SetRect(&rect, 3, 2, 3 + 9, 2 + 9);
        ok(DrawEdge(hdcMeta, &rect, EDGE_RAISED, s_Directions[d].Flags | BF_MIDDLE), "Failed\n");
        metafile = CloseMetaFile(hdcMeta);
        ok(metafile != NULL, "No metafile\n");
        Clear();
        PlayMetaFile(s_hdc, metafile);
        CompareSquare("metafile", d, 1, 1, FALSE);
        DeleteMetaFile(metafile);

        hdcMeta = CreateEnhMetaFileW(s_hdc, NULL, NULL, NULL);
        SetRect(&rect, 3, 2, 3 + 9, 2 + 9);
        ok(DrawEdge(hdcMeta, &rect, EDGE_RAISED, s_Directions[d].Flags | BF_MIDDLE), "Failed\n");
        enhanced = CloseEnhMetaFile(hdcMeta);
        ok(enhanced != NULL, "No enhanced metafile\n");
        if (GetEnhMetaFileHeader(enhanced, sizeof(header), &header))
        {
            rect = *(RECT *)&header.rclBounds;
            ok(rect.left == 3 && rect.top == 2 && rect.right == 11 && rect.bottom == 10, "Bounds %s\n", wine_dbgstr_rect(&rect));
            Clear();
            PlayEnhMetaFile(s_hdc, enhanced, &rect);
            CompareSquare("enhanced metafile", d, 1, 1, FALSE);
        }
        DeleteEnhMetaFile(enhanced);
    }
}

START_TEST(DrawEdge)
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

    s_hdc = CreateCompatibleDC(NULL);
    bitmap = CreateDIBSection(s_hdc, &info, DIB_RGB_COLORS, (void **)&s_bits, NULL, 0);
    ok(s_hdc != NULL && bitmap != NULL, "No canvas\n");
    if (!s_hdc || !bitmap)
        return;
    old = SelectObject(s_hdc, bitmap);

    Test_Pictures(EDGE_RAISED, s_WideTwo, s_TallTwo);
    Test_Pictures(EDGE_SUNKEN, s_WideTwo, s_TallTwo);
    Test_Pictures(BDR_RAISEDOUTER, s_WideOne, s_TallOne);
    Test_Contexts();
    Test_Metafiles();

    SelectObject(s_hdc, old);
    DeleteObject(bitmap);
    DeleteDC(s_hdc);
}
