/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TextOut with TA_UPDATECP moves the current position to the end of the text
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * On Windows 10 (19045) the position moves by the width of the text: for every character and every text, at every size
 * from 9 to 200, upright, bold and italic, for scalable fonts and those made of bitmaps, and with a world transform of 2.
 * Text turned by 90 degrees moves it up by that width and leaves x as it was. Right-aligned text moves it back by the
 * width, centred text leaves it. With distances for the characters the sum of all of them counts, not the font.
 */

#include "precomp.h"

#define CX_BITMAP 1600
#define CY_BITMAP 700
#define X_START 300
#define Y_START 400

static const struct
{
    const WCHAR *String;
    INT Length;
} s_Texts[] =
{
    { L"H", 1 }, { L"a", 1 }, { L"g", 1 }, { L"i", 1 }, { L"f", 1 }, { L" ", 1 }, { L"Hagi", 4 }, { L"Hagi ", 5 },
    { L"  ", 2 }, { L"To, W.", 6 },
};

static HFONT CreateTestFont(const WCHAR *Face, INT Height, INT Angle, INT Weight, BOOL Italic, BYTE Quality)
{
    return CreateFontW(Height, 0, Angle, Angle, Weight, Italic, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, Quality, DEFAULT_PITCH, Face);
}

/* Draws at the current position and returns by how much it moved */
static POINT DrawMoved(HDC hDC, const WCHAR *String, INT Length)
{
    POINT pt = { -10000, -10000 };

    MoveToEx(hDC, X_START, Y_START, NULL);
    /* The coordinates given are not used */
    ok(TextOutW(hDC, 7, 9, String, Length), "TextOutW failed\n");
    GetCurrentPositionEx(hDC, &pt);
    pt.x -= X_START;
    pt.y -= Y_START;
    return pt;
}

static VOID TestFont(HDC hDC, const WCHAR *Face, INT Height, INT Weight, BOOL Italic, BYTE Quality, UINT Align)
{
    HGDIOBJ hOld = SelectObject(hDC, CreateTestFont(Face, Height, 0, Weight, Italic, Quality));
    UINT i;
    INT x;

    SetTextAlign(hDC, TA_UPDATECP | TA_LEFT | Align);
    for (i = 0; i < ARRAYSIZE(s_Texts); i++)
    {
        SIZE Size = { -1, -1 };
        POINT pt;

        GetTextExtentPoint32W(hDC, s_Texts[i].String, s_Texts[i].Length, &Size);
        pt = DrawMoved(hDC, s_Texts[i].String, s_Texts[i].Length);
        ok(pt.x == Size.cx && pt.y == 0, "%S %d, weight %d, italic %d, quality %d, align %u, '%S': moved by %ld,%ld, expected %ld,0\n",
           Face, Height, Weight, Italic, Quality, Align, s_Texts[i].String, pt.x, pt.y, Size.cx);

        SetTextAlign(hDC, TA_UPDATECP | TA_RIGHT | Align);
        pt = DrawMoved(hDC, s_Texts[i].String, s_Texts[i].Length);
        ok(pt.x == -Size.cx && pt.y == 0, "%S %d, weight %d, italic %d, quality %d, align %u, '%S': right-aligned moved by %ld,%ld, expected %ld,0\n",
           Face, Height, Weight, Italic, Quality, Align, s_Texts[i].String, pt.x, pt.y, -Size.cx);

        SetTextAlign(hDC, TA_UPDATECP | TA_CENTER | Align);
        pt = DrawMoved(hDC, s_Texts[i].String, s_Texts[i].Length);
        ok(pt.x == 0 && pt.y == 0, "%S %d, weight %d, italic %d, quality %d, align %u, '%S': centred moved by %ld,%ld, expected 0,0\n",
           Face, Height, Weight, Italic, Quality, Align, s_Texts[i].String, pt.x, pt.y);
        SetTextAlign(hDC, TA_UPDATECP | TA_LEFT | Align);
    }

    /* Two pieces, the second one where the first ended */
    for (i = 0, x = 0; i < 2; i++)
    {
        SIZE Size = { -1, -1 };

        GetTextExtentPoint32W(hDC, i ? L"gi" : L"Ha ", i ? 2 : 3, &Size);
        x += Size.cx;
    }
    {
        POINT pt = { -1, -1 };

        MoveToEx(hDC, X_START, Y_START, NULL);
        TextOutW(hDC, 0, 0, L"Ha ", 3);
        TextOutW(hDC, 0, 0, L"gi", 2);
        GetCurrentPositionEx(hDC, &pt);
        ok(pt.x - X_START == x && pt.y == Y_START, "%S %d, weight %d, italic %d: two pieces moved by %ld,%ld, expected %d,0\n",
           Face, Height, Weight, Italic, pt.x - X_START, pt.y - Y_START, x);
    }

    SetTextAlign(hDC, TA_LEFT | TA_TOP);
    DeleteObject(SelectObject(hDC, hOld));
}

/* A quarter turn: the text runs up */
static VOID TestTurned(HDC hDC, const WCHAR *Face, INT Height)
{
    HGDIOBJ hOld;
    INT Widths[ARRAYSIZE(s_Texts)];
    UINT i;

    hOld = SelectObject(hDC, CreateTestFont(Face, Height, 0, FW_NORMAL, FALSE, ANTIALIASED_QUALITY));
    for (i = 0; i < ARRAYSIZE(s_Texts); i++)
    {
        SIZE Size = { -1, -1 };

        GetTextExtentPoint32W(hDC, s_Texts[i].String, s_Texts[i].Length, &Size);
        Widths[i] = Size.cx;
    }
    DeleteObject(SelectObject(hDC, hOld));

    hOld = SelectObject(hDC, CreateTestFont(Face, Height, 900, FW_NORMAL, FALSE, ANTIALIASED_QUALITY));
    SetTextAlign(hDC, TA_UPDATECP | TA_LEFT | TA_TOP);
    for (i = 0; i < ARRAYSIZE(s_Texts); i++)
    {
        POINT pt = DrawMoved(hDC, s_Texts[i].String, s_Texts[i].Length);

        ok(pt.x == 0 && pt.y == -Widths[i], "%S %d turned, '%S': moved by %ld,%ld, expected 0,%d\n",
           Face, Height, s_Texts[i].String, pt.x, pt.y, -Widths[i]);

        SetTextAlign(hDC, TA_UPDATECP | TA_RIGHT | TA_TOP);
        pt = DrawMoved(hDC, s_Texts[i].String, s_Texts[i].Length);
        ok(pt.x == 0 && pt.y == Widths[i], "%S %d turned, right-aligned, '%S': moved by %ld,%ld, expected 0,%d\n",
           Face, Height, s_Texts[i].String, pt.x, pt.y, Widths[i]);
        SetTextAlign(hDC, TA_UPDATECP | TA_LEFT | TA_TOP);
    }
    SetTextAlign(hDC, TA_LEFT | TA_TOP);
    DeleteObject(SelectObject(hDC, hOld));
}

static const XFORM s_Twice = { 2, 0, 0, 2, 100, 100 };
static const XFORM s_Half = { 0.5f, 0, 0, 0.5f, 100, 100 };
static const XFORM s_Mirrored = { -1, 0, 0, 1, 500, 100 };
static const XFORM s_Turned = { 0, 1, -1, 0, 500, 100 };

/* The distances of five characters */
static const INT s_Even[5] = { 11, 11, 11, 11, 11 };
static const INT s_Different[5] = { 3, 20, 0, 9, 40 };
static const INT s_LastNegative[5] = { 20, 20, 20, 20, -15 };
static const INT s_Steps[10] = { 11, 2, 11, -5, 11, 0, 11, 7, 11, 1 };

static const struct
{
    const char *Name;
    const INT *Dx;
    UINT Options;
} s_Distances[4] =
{
    { "even", s_Even, 0 }, { "different", s_Different, 0 }, { "last negative", s_LastNegative, 0 },
    { "with steps", s_Steps, ETO_PDY },
};

/* How far the position moves on Windows: for each of the distances above left-aligned, centred and right-aligned */
static const struct
{
    const char *Name;
    const XFORM *Transform;
    INT Angle;
    POINT Moved[4][3];
} s_Places[] =
{
    { "plain", NULL, 0,
      { { { 55, 0 }, { 0, 0 }, { -55, 0 } }, { { 72, 0 }, { 0, 0 }, { -72, 0 } },
        { { 65, 0 }, { 0, 0 }, { -65, 0 } }, { { 55, -5 }, { 0, -5 }, { -55, -5 } } } },
    { "twice", &s_Twice, 900,
      { { { 0, -55 }, { 0, 0 }, { 0, 55 } }, { { 0, -72 }, { 0, 0 }, { 0, 72 } },
        { { 0, -65 }, { 0, 0 }, { 0, 65 } }, { { -5, -55 }, { 0, 0 }, { 5, 55 } } } },
    { "mirrored page", &s_Mirrored, 300,
      { { { 48, -28 }, { 0, 0 }, { -47, 27 } }, { { 63, -36 }, { 0, 0 }, { -62, 36 } },
        { { 57, -33 }, { 0, 0 }, { -56, 32 } }, { { 46, -32 }, { 0, 0 }, { -45, 31 } } } },
    { "half", &s_Half, 0,
      { { { 54, 0 }, { 0, 0 }, { -56, 0 } }, { { 72, 0 }, { 0, 0 }, { -72, 0 } },
        { { 64, 0 }, { 0, 0 }, { -66, 0 } }, { { 54, -6 }, { 0, -6 }, { -56, -6 } } } },
    { "half", &s_Half, 900,
      { { { 0, -56 }, { 0, 0 }, { 0, 54 } }, { { 0, -72 }, { 0, 0 }, { 0, 72 } },
        { { 0, -66 }, { 0, 0 }, { 0, 64 } }, { { -6, -56 }, { 0, 0 }, { 4, 54 } } } },
    { "mirrored page", &s_Mirrored, 0,
      { { { 55, 0 }, { 0, 0 }, { -55, 0 } }, { { 72, 0 }, { 0, 0 }, { -72, 0 } },
        { { 65, 0 }, { 0, 0 }, { -65, 0 } }, { { 55, -5 }, { 0, 0 }, { -55, 5 } } } },
    { "turned page", &s_Turned, 0,
      { { { 55, 0 }, { 0, 0 }, { -55, 0 } }, { { 72, 0 }, { 0, 0 }, { -72, 0 } },
        { { 65, 0 }, { 0, 0 }, { -65, 0 } }, { { 55, -5 }, { 0, 0 }, { -55, 5 } } } },
};

static VOID TestDistances(HDC hDC)
{
    static const UINT Aligns[3] = { TA_LEFT, TA_CENTER, TA_RIGHT };
    UINT i, j, k;

    for (i = 0; i < ARRAYSIZE(s_Places); i++)
    {
        HGDIOBJ hOld = SelectObject(hDC, CreateTestFont(L"Carlito", -20, s_Places[i].Angle, FW_NORMAL, FALSE,
                                                        ANTIALIASED_QUALITY));

        if (s_Places[i].Transform)
        {
            SetGraphicsMode(hDC, GM_ADVANCED);
            ok(SetWorldTransform(hDC, s_Places[i].Transform), "SetWorldTransform failed\n");
        }

        for (j = 0; j < ARRAYSIZE(s_Distances); j++)
        {
            for (k = 0; k < ARRAYSIZE(Aligns); k++)
            {
                const POINT *Expected = &s_Places[i].Moved[j][k];
                POINT pt = { -10000, -10000 };

                SetTextAlign(hDC, TA_UPDATECP | Aligns[k]);
                MoveToEx(hDC, 30, 40, NULL);
                ok(ExtTextOutW(hDC, 0, 0, s_Distances[j].Options, NULL, L"Hagi ", 5, s_Distances[j].Dx),
                   "ExtTextOutW failed\n");
                GetCurrentPositionEx(hDC, &pt);
                ok(pt.x - 30 == Expected->x && pt.y - 40 == Expected->y,
                   "%s, angle %d, distances %s, align %u: moved by %ld,%ld, expected %ld,%ld\n",
                   s_Places[i].Name, s_Places[i].Angle, s_Distances[j].Name, Aligns[k],
                   pt.x - 30, pt.y - 40, Expected->x, Expected->y);
            }
        }

        if (s_Places[i].Transform)
        {
            ModifyWorldTransform(hDC, NULL, MWT_IDENTITY);
            SetGraphicsMode(hDC, GM_COMPATIBLE);
        }
        SetTextAlign(hDC, TA_LEFT | TA_TOP);
        DeleteObject(SelectObject(hDC, hOld));
    }
}

START_TEST(TextOutPosition)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX_BITMAP, -CY_BITMAP, 1, 32, BI_RGB } };
    static const INT Heights[] = { -9, -13, -16, -20, -32, -48, -64, -96, -200 };
    static const BYTE Qualities[] = { ANTIALIASED_QUALITY, NONANTIALIASED_QUALITY, CLEARTYPE_QUALITY };
    XFORM Twice = { 2, 0, 0, 2, -300, -300 };
    PVOID pvBits = NULL;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    HDC hDC;
    UINT i, j;

    hDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    ok(hBitmap != NULL, "No bitmap\n");
    if (!hBitmap)
    {
        DeleteDC(hDC);
        return;
    }
    hOld = SelectObject(hDC, hBitmap);

    for (i = 0; i < ARRAYSIZE(Heights); i++)
    {
        for (j = 0; j < ARRAYSIZE(Qualities); j++)
            TestFont(hDC, L"Carlito", Heights[i], FW_NORMAL, FALSE, Qualities[j], TA_TOP);
        TestFont(hDC, L"Carlito", Heights[i], FW_BOLD, FALSE, ANTIALIASED_QUALITY, TA_TOP);
        TestFont(hDC, L"Carlito", Heights[i], FW_NORMAL, TRUE, ANTIALIASED_QUALITY, TA_TOP);
        TestFont(hDC, L"Tahoma", Heights[i], FW_NORMAL, TRUE, ANTIALIASED_QUALITY, TA_TOP);
    }
    TestFont(hDC, L"Tahoma", -13, FW_NORMAL, FALSE, DEFAULT_QUALITY, TA_BASELINE);
    TestFont(hDC, L"Tahoma", -13, FW_NORMAL, FALSE, DEFAULT_QUALITY, TA_BOTTOM);
    TestFont(hDC, L"Courier", 13, FW_NORMAL, FALSE, DEFAULT_QUALITY, TA_TOP);
    TestFont(hDC, L"Courier", 13, FW_BOLD, FALSE, DEFAULT_QUALITY, TA_TOP);
    TestFont(hDC, L"MS Sans Serif", 13, FW_NORMAL, FALSE, DEFAULT_QUALITY, TA_TOP);

    TestTurned(hDC, L"Carlito", -20);
    TestDistances(hDC);

    /* The layout from right to left mirrors a memory DC: the same moves in its own units */
    ok(SetLayout(hDC, LAYOUT_RTL) != GDI_ERROR, "SetLayout failed\n");
    TestFont(hDC, L"Carlito", -20, FW_NORMAL, FALSE, ANTIALIASED_QUALITY, TA_TOP);
    TestFont(hDC, L"Carlito", -33, FW_BOLD, FALSE, ANTIALIASED_QUALITY, TA_TOP);
    SetLayout(hDC, 0);

    ok(SetGraphicsMode(hDC, GM_ADVANCED) != 0, "SetGraphicsMode failed\n");
    ok(SetWorldTransform(hDC, &Twice), "SetWorldTransform failed\n");
    TestFont(hDC, L"Carlito", -20, FW_NORMAL, FALSE, ANTIALIASED_QUALITY, TA_TOP);
    TestFont(hDC, L"Carlito", -20, FW_BOLD, FALSE, ANTIALIASED_QUALITY, TA_TOP);
    ModifyWorldTransform(hDC, NULL, MWT_IDENTITY);

    SelectObject(hDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
