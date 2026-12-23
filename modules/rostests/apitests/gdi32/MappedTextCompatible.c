/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the size of TrueType text under a mapping mode in the compatible graphics mode
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 400
#define CY 300
#define ORG_X 200
#define ORG_Y 150

typedef struct
{
    LONG Left, Top, Right, Bottom; /* relative to the viewport origin, inclusive */
    LONG Width, Height;
    LONG TopRow, BottomRow; /* number of set pixels in the first and the last row of the box */
    LONG LeftColumn, RightColumn;
} INK;

static HDC s_hdc;
static DWORD *s_pBits;

static void
Measure(INK *Ink)
{
    LONG x, y, Left = CX, Top = CY, Right = -1, Bottom = -1;

    GdiFlush();

    ZeroMemory(Ink, sizeof(*Ink));
    for (y = 0; y < CY; y++)
    {
        for (x = 0; x < CX; x++)
        {
            if ((s_pBits[y * CX + x] & 0xFFFFFF) == 0xFFFFFF)
                continue;
            Left = min(Left, x);
            Right = max(Right, x);
            Top = min(Top, y);
            Bottom = max(Bottom, y);
        }
    }
    ok(Right >= 0, "nothing was drawn\n");
    if (Right < 0)
        return;

    for (x = Left; x <= Right; x++)
    {
        Ink->TopRow += (s_pBits[Top * CX + x] & 0xFFFFFF) != 0xFFFFFF;
        Ink->BottomRow += (s_pBits[Bottom * CX + x] & 0xFFFFFF) != 0xFFFFFF;
    }
    for (y = Top; y <= Bottom; y++)
    {
        Ink->LeftColumn += (s_pBits[y * CX + Left] & 0xFFFFFF) != 0xFFFFFF;
        Ink->RightColumn += (s_pBits[y * CX + Right] & 0xFFFFFF) != 0xFFFFFF;
    }
    Ink->Left = Left - ORG_X;
    Ink->Right = Right - ORG_X;
    Ink->Top = Top - ORG_Y;
    Ink->Bottom = Bottom - ORG_Y;
    Ink->Width = Right - Left + 1;
    Ink->Height = Bottom - Top + 1;
}

/* Draw with the logical start point 0,0 under window extent wx,wy and viewport extent vx,vy, and measure it */
static void
Draw(INK *Ink, int GraphicsMode, int wx, int wy, int vx, int vy, PCWSTR String, const INT *Dx)
{
    memset(s_pBits, 0xFF, CX * CY * sizeof(DWORD));
    SetGraphicsMode(s_hdc, GraphicsMode);
    SetMapMode(s_hdc, MM_ANISOTROPIC);
    SetWindowExtEx(s_hdc, wx, wy, NULL);
    SetViewportExtEx(s_hdc, vx, vy, NULL);
    SetViewportOrgEx(s_hdc, ORG_X, ORG_Y, NULL);
    ok(ExtTextOutW(s_hdc, 0, 0, 0, NULL, String, lstrlenW(String), Dx), "ExtTextOutW failed\n");
    Measure(Ink);
}

#define ok_near(value, expected, tolerance) \
    ok(labs((value) - (expected)) <= (tolerance), #value " = %ld, expected about %ld\n", (LONG)(value), (LONG)(expected))

static HFONT
MakeFont(PCWSTR Face, LONG Height)
{
    return CreateFontW(Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, Face);
}

/* The two boxes of ink hold the same pixels */
static BOOL
SameInk(const DWORD *pSaved, const INK *Saved, const INK *Ink)
{
    LONG x, y;

    if (Saved->Width != Ink->Width || Saved->Height != Ink->Height)
        return FALSE;
    for (y = 0; y < Ink->Height; y++)
    {
        for (x = 0; x < Ink->Width; x++)
        {
            if (pSaved[(Saved->Top + ORG_Y + y) * CX + Saved->Left + ORG_X + x] !=
                s_pBits[(Ink->Top + ORG_Y + y) * CX + Ink->Left + ORG_X + x])
            {
                return FALSE;
            }
        }
    }
    return TRUE;
}

/* A mapping that changes no size draws what MM_TEXT draws */
static void
Test_SameSize(void)
{
    static DWORD Saved[CX * CY];
    INK Text, Ink;

    Draw(&Text, GM_COMPATIBLE, 1, 1, 1, 1, L"LRg", NULL);
    memcpy(Saved, s_pBits, sizeof(Saved));

    Draw(&Ink, GM_COMPATIBLE, 1000, 1000, 1000, 1000, L"LRg", NULL);
    ok(SameInk(Saved, &Text, &Ink), "1000:1000 differs from MM_TEXT\n");

    /* A mirrored DC flips the mapping: the text is not mirrored and keeps its size */
    SetMapMode(s_hdc, MM_TEXT);
    SetViewportOrgEx(s_hdc, 0, 0, NULL);
    SetLayout(s_hdc, LAYOUT_RTL);
    memset(s_pBits, 0xFF, CX * CY * sizeof(DWORD));
    ok(ExtTextOutW(s_hdc, ORG_X, ORG_Y, 0, NULL, L"LRg", 3, NULL), "ExtTextOutW failed\n");
    Measure(&Ink);
    ok(SameInk(Saved, &Text, &Ink), "the right to left layout differs from MM_TEXT\n");
    SetLayout(s_hdc, 0);
}

/* A width the font asks for is in logical units: it follows the horizontal factor */
static void
Test_AskedWidth(void)
{
    HFONT hFont, hOld;
    INK Text, Wide;

    hFont = CreateFontW(-40, 30, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_TT_ONLY_PRECIS,
                        CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Tahoma");
    hOld = SelectObject(s_hdc, hFont);
    Draw(&Text, GM_COMPATIBLE, 100, 100, 100, 100, L"LLL", NULL);
    Draw(&Wide, GM_COMPATIBLE, 100, 100, 200, 100, L"LLL", NULL);
    ok_near(Wide.Width, Text.Width * 2, 6);
    ok_near(Wide.Height, Text.Height, 2);
    SelectObject(s_hdc, hOld);
    DeleteObject(hFont);
}

/* A face with embedded bitmaps at this size: the text is scaled all the same */
static void
Test_EmbeddedStrikes(void)
{
    HFONT hFont = MakeFont(L"Tahoma", -11), hOld;
    INK Small, Large;

    hOld = SelectObject(s_hdc, hFont);
    Draw(&Small, GM_COMPATIBLE, 100, 100, 100, 100, L"L", NULL);
    Draw(&Large, GM_COMPATIBLE, 100, 100, 400, 400, L"L", NULL);
    ok_near(Large.Height, Small.Height * 4, 5);
    Draw(&Large, GM_ADVANCED, 100, 100, 400, 400, L"L", NULL);
    ok_near(Large.Height, Small.Height * 4, 5);
    SelectObject(s_hdc, hOld);
    DeleteObject(hFont);
}

#define FNT_HEADER      118
#define FNT_CHARS       95      /* from the space to the tilde */
#define FNT_TABLE       ((FNT_CHARS + 1) * 4)
#define FNT_ROWS        16
#define FNT_NAME_AT     (FNT_HEADER + FNT_TABLE + FNT_CHARS * FNT_ROWS)

static void
Put16(BYTE *p, WORD Value)
{
    p[0] = LOBYTE(Value);
    p[1] = HIBYTE(Value);
}

/* A raster font of 8 by 16 cells in which every character but the space is an L */
static HANDLE
AddBitmapFont(void)
{
    static const char Name[] = "Mapped Strike";
    static BYTE Fnt[FNT_NAME_AT + sizeof(Name)];
    DWORD Count = 0;
    UINT i, Row;

    Put16(Fnt, 0x200);
    Put16(Fnt + 2, sizeof(Fnt));
    Put16(Fnt + 68, 10);            /* points */
    Put16(Fnt + 70, 96);
    Put16(Fnt + 72, 96);
    Put16(Fnt + 74, 13);            /* ascent */
    Put16(Fnt + 83, FW_NORMAL);
    Put16(Fnt + 86, 8);             /* cell width and height */
    Put16(Fnt + 88, FNT_ROWS);
    Put16(Fnt + 91, 8);
    Put16(Fnt + 93, 8);
    Fnt[95] = ' ';
    Fnt[96] = '~';
    Fnt[97] = '?' - ' ';
    Put16(Fnt + 99, 1);             /* bytes per row of the whole strip */
    Put16(Fnt + 105, FNT_NAME_AT);
    Put16(Fnt + 113, FNT_HEADER + FNT_TABLE);
    for (i = 0; i <= FNT_CHARS; i++)
    {
        Put16(Fnt + FNT_HEADER + i * 4, 8);
        Put16(Fnt + FNT_HEADER + i * 4 + 2, FNT_HEADER + FNT_TABLE + i * FNT_ROWS);
    }
    for (i = 1; i < FNT_CHARS; i++)
    {
        for (Row = 2; Row < 14; Row++)
            Fnt[FNT_HEADER + FNT_TABLE + i * FNT_ROWS + Row] = Row < 12 ? 0xC0 : 0xFE;
    }
    memcpy(Fnt + FNT_NAME_AT, Name, sizeof(Name));

    return AddFontMemResourceEx(Fnt, sizeof(Fnt), NULL, &Count);
}

/* The advances of a bitmap font fit its glyphs under a mapping */
static void
Test_BitmapFont(void)
{
    static const struct { int Window, Viewport; } Maps[] = { { 100, 50 }, { 100, 200 } };
    HANDLE hResource = AddBitmapFont();
    HFONT hFont, hOld;
    WCHAR Face[LF_FACESIZE] = L"";
    INK Text, One, Two;
    UINT i;

    if (!hResource)
    {
        skip("A bitmap font cannot be added\n");
        return;
    }
    hFont = MakeFont(L"Mapped Strike", FNT_ROWS);
    hOld = SelectObject(s_hdc, hFont);
    GetTextFaceW(s_hdc, _countof(Face), Face);
    if (wcscmp(Face, L"Mapped Strike") == 0)
    {
        Draw(&Text, GM_COMPATIBLE, 1, 1, 1, 1, L"L", NULL);
        for (i = 0; i < _countof(Maps); i++)
        {
            Draw(&One, GM_COMPATIBLE, Maps[i].Window, Maps[i].Window, Maps[i].Viewport, Maps[i].Viewport, L"L", NULL);
            Draw(&Two, GM_COMPATIBLE, Maps[i].Window, Maps[i].Window, Maps[i].Viewport, Maps[i].Viewport, L"LL", NULL);
            ok(Two.Width - One.Width >= One.Width && Two.Width - One.Width <= One.Width * 2,
               "%u: the advance is %ld, the glyph %ld wide\n", i, Two.Width - One.Width, One.Width);
            /* Whether a bitmap font is enlarged by whole factors is not measured: here it keeps its size */
            if (is_reactos())
                ok(One.Width == Text.Width && One.Height == Text.Height, "%u: %ld x %ld\n", i, One.Width, One.Height);
        }
    }
    else
    {
        skip("The bitmap font was not selected\n");
    }
    SelectObject(s_hdc, hOld);
    DeleteObject(hFont);
    RemoveFontMemResourceEx(hResource);
}

static BOOL
HasInk(void)
{
    UINT i;

    GdiFlush();
    for (i = 0; i < CX * CY; i++)
    {
        if ((s_pBits[i] & 0xFFFFFF) != 0xFFFFFF)
            return TRUE;
    }
    return FALSE;
}

/* A transform that makes a glyph enormous: the call returns */
/* TA_UPDATECP leaves the current position, a logical one, at the end of the string */
static void
Test_CurrentPosition(void)
{
    static const int Scales[] = { 1, 2 };
    POINT pt;
    SIZE Size;
    UINT i;

    SetMapMode(s_hdc, MM_ANISOTROPIC);
    SetViewportOrgEx(s_hdc, ORG_X, ORG_Y, NULL);
    for (i = 0; i < _countof(Scales); i++)
    {
        SetWindowExtEx(s_hdc, 1, 1, NULL);
        SetViewportExtEx(s_hdc, Scales[i], Scales[i], NULL);
        SetTextAlign(s_hdc, TA_BASELINE | TA_UPDATECP);
        MoveToEx(s_hdc, 10, 10, NULL);
        ok(ExtTextOutW(s_hdc, 0, 0, 0, NULL, L"LLL", 3, NULL), "ExtTextOutW failed\n");
        ok(GetTextExtentPoint32W(s_hdc, L"LLL", 3, &Size), "no extent\n");
        ok(GetCurrentPositionEx(s_hdc, &pt), "no current position\n");
        ok(labs(pt.x - (10 + Size.cx)) <= 6, "scale %d: moved to %ld, extent %ld\n", Scales[i], pt.x, Size.cx);
        ok(pt.y == 10, "scale %d: moved to y %ld\n", Scales[i], pt.y);
    }
    SetTextAlign(s_hdc, TA_LEFT | TA_TOP);
    SetViewportOrgEx(s_hdc, 0, 0, NULL);
    SetMapMode(s_hdc, MM_TEXT);
}

static void
Test_HugeScale(void)
{
    static const int Scales[] = { 150, 1000, 1000000 };
    HFONT hFont = MakeFont(L"Tahoma", -100), hOld;
    XFORM Xform = { 0 };
    POINT pt;
    INK Ink;
    UINT i, Mode;
    BOOL bRet;

    hOld = SelectObject(s_hdc, hFont);

    /* A large but reasonable size is drawn */
    memset(s_pBits, 0xFF, CX * CY * sizeof(DWORD));
    SetGraphicsMode(s_hdc, GM_COMPATIBLE);
    SetMapMode(s_hdc, MM_ANISOTROPIC);
    SetWindowExtEx(s_hdc, 1, 1, NULL);
    SetViewportExtEx(s_hdc, 20, 20, NULL);
    SetViewportOrgEx(s_hdc, ORG_X, ORG_Y, NULL);
    SetTextAlign(s_hdc, TA_BASELINE);
    ok(ExtTextOutW(s_hdc, 0, 0, 0, NULL, L"L", 1, NULL), "ExtTextOutW failed\n");
    ok(HasInk(), "nothing was drawn\n");

    for (i = 0; i < _countof(Scales); i++)
    {
        for (Mode = GM_COMPATIBLE; Mode <= GM_ADVANCED; Mode++)
        {
            memset(s_pBits, 0xFF, CX * CY * sizeof(DWORD));
            SetGraphicsMode(s_hdc, Mode);
            SetViewportExtEx(s_hdc, Scales[i], Scales[i], NULL);
            SetTextAlign(s_hdc, TA_BASELINE | TA_UPDATECP);
            MoveToEx(s_hdc, 0, 0, NULL);
            bRet = ExtTextOutW(s_hdc, 0, 0, 0, NULL, L"L", 1, NULL);
            /* What Windows draws at these sizes is not measured */
            if (is_reactos())
            {
                /* At the last scale the matrix itself has no room for the factor */
                if (Scales[i] <= 1000)
                    ok(!bRet, "mode %u, scale %d: the call succeeded\n", Mode, Scales[i]);
                else
                    ok(!bRet || !HasInk(), "mode %u, scale %d: text was drawn\n", Mode, Scales[i]);
                GetCurrentPositionEx(s_hdc, &pt);
                ok(bRet || (pt.x == 0 && pt.y == 0), "mode %u, scale %d: moved to %ld,%ld\n",
                   Mode, Scales[i], pt.x, pt.y);
            }
        }
    }

    SetGraphicsMode(s_hdc, GM_ADVANCED);
    ModifyWorldTransform(s_hdc, &Xform, MWT_IDENTITY);
    SetTextAlign(s_hdc, TA_LEFT | TA_TOP);
    Draw(&Ink, GM_COMPATIBLE, 1, 1, 1, 1, L"L", NULL);
    SelectObject(s_hdc, hOld);
    DeleteObject(hFont);
}

START_TEST(MappedTextCompatible)
{
    static const INT Dx[] = { 40, 40 };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, -CY, 1, 32, BI_RGB } };
    HBITMAP hbm;
    HFONT hFont;
    INK Full, Half, Advanced, Tall, Wide, Flipped, Pair;

    s_hdc = CreateCompatibleDC(NULL);
    hbm = CreateDIBSection(s_hdc, &bmi, DIB_RGB_COLORS, (PVOID *)&s_pBits, NULL, 0);
    hFont = CreateFontW(-40, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_TT_ONLY_PRECIS,
                        CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Tahoma");
    if (!s_hdc || !hbm || !hFont)
    {
        skip("Failed to create the objects\n");
        return;
    }
    SelectObject(s_hdc, hbm);
    SelectObject(s_hdc, hFont);

    Draw(&Full, GM_COMPATIBLE, 100, 100, 100, 100, L"LLL", NULL);

    /* A mapping that halves everything halves the text too, as it does in the advanced mode */
    Draw(&Half, GM_COMPATIBLE, 100, 100, 50, 50, L"LLL", NULL);
    ok_near(Half.Height, Full.Height / 2, 2);
    ok_near(Half.Width, Full.Width / 2, 4);
    Draw(&Advanced, GM_ADVANCED, 100, 100, 50, 50, L"LLL", NULL);
    ok_near(Half.Height, Advanced.Height, 2);
    ok_near(Half.Width, Advanced.Width, 4);

    /* The vertical factor scales the height of the text, the horizontal one does not */
    Draw(&Tall, GM_COMPATIBLE, 100, 100, 100, 200, L"LLL", NULL);
    ok_near(Tall.Height, Full.Height * 2, 3);
    Draw(&Wide, GM_COMPATIBLE, 100, 100, 200, 100, L"LLL", NULL);
    ok_near(Wide.Height, Full.Height, 2);

    /* The distances in lpDx are logical units */
    Draw(&Pair, GM_COMPATIBLE, 100, 100, 200, 100, L"ll", Dx);
    Draw(&Flipped, GM_COMPATIBLE, 100, 100, 200, 100, L"l", Dx);
    ok_near(Pair.Width - Flipped.Width, 80, 2);
    Draw(&Pair, GM_COMPATIBLE, 100, 100, 50, 50, L"ll", Dx);
    Draw(&Flipped, GM_COMPATIBLE, 100, 100, 50, 50, L"l", Dx);
    ok_near(Pair.Width - Flipped.Width, 20, 2);

    /* Text is written right side up and from left to right whatever the mapping flips: the foot of an L
     * stays at the bottom and its stem on the left */
    Draw(&Flipped, GM_COMPATIBLE, 100, 100, 50, -50, L"L", NULL);
    ok(Flipped.BottomRow > Flipped.TopRow, "bottom row %ld, top row %ld\n", Flipped.BottomRow, Flipped.TopRow);
    ok_near(Flipped.Height, Full.Height / 2, 2);
    Draw(&Flipped, GM_COMPATIBLE, 100, 100, -50, 50, L"L", NULL);
    ok(Flipped.LeftColumn > Flipped.RightColumn, "left column %ld, right column %ld\n",
       Flipped.LeftColumn, Flipped.RightColumn);
    ok_near(Flipped.Height, Full.Height / 2, 2);

    Test_SameSize();
    Test_AskedWidth();
    Test_EmbeddedStrikes();
    Test_BitmapFont();
    Test_CurrentPosition();
    Test_HugeScale();

    DeleteDC(s_hdc);
    DeleteObject(hFont);
    DeleteObject(hbm);
}
