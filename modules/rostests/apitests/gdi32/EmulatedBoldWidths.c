/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The widths of text whose bold the system makes itself, and that every function agrees on them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The numbers were read on Windows 10 (19045): a character of the emulated bold font is one pixel wider than the regular
 * one. One without a width stays without one. The box is the pixels that the regular character covers when it is drawn
 * with the quality of the font, and one more. Above 50 pixels the regular character is that of a font one pixel smaller
 * and the box one pixel wider, above 100 pixels both by two, and so on. They hold for media/fonts/Carlito-Regular.ttf, version 1.104.
 */

#include "precomp.h"

/* A copy of Carlito under this name has no bold font: it is emulated */
#define RENAMED_FACE "Warlito"

#define CHAR_COUNT 6
static const WCHAR s_Chars[CHAR_COUNT] = { 'H', 'a', 'g', 'i', ' ', 0x310 };

typedef struct
{
    INT Height;
    BYTE Quality;
    ABC abc[CHAR_COUNT];
} BOLD_BOXES;

static const BOLD_BOXES s_Boxes[] =
{
    { 9, NONANTIALIASED_QUALITY, { { 1, 5, 1 }, { 0, 5, 0 }, { 0, 5, 0 }, { 0, 3, 0 }, { 0, 1, 2 }, { -1, 3, -2 } } },
    { 9, ANTIALIASED_QUALITY, { { 0, 6, 1 }, { 0, 5, 0 }, { 0, 5, 0 }, { 0, 3, 0 }, { 0, 1, 2 }, { -2, 5, -3 } } },
    { 13, NONANTIALIASED_QUALITY, { { 1, 7, 1 }, { 1, 5, 1 }, { 0, 7, 0 }, { 1, 2, 1 }, { 0, 1, 3 }, { -2, 5, -3 } } },
    { 13, ANTIALIASED_QUALITY, { { 1, 8, 0 }, { 0, 7, 0 }, { 0, 7, 0 }, { 0, 4, 0 }, { 0, 1, 3 }, { -2, 5, -3 } } },
    { 13, CLEARTYPE_QUALITY, { { 0, 9, 0 }, { 0, 7, 0 }, { 0, 7, 0 }, { 0, 4, 0 }, { 0, 1, 3 }, { -2, 5, -3 } } },
    { 20, NONANTIALIASED_QUALITY, { { 1, 11, 1 }, { 1, 8, 2 }, { 1, 9, 0 }, { 1, 3, 2 }, { 0, 1, 5 }, { -3, 7, -4 } } },
    { 20, ANTIALIASED_QUALITY, { { 1, 11, 1 }, { 0, 10, 1 }, { 0, 10, 0 }, { 1, 4, 1 }, { 0, 1, 5 }, { -3, 7, -4 } } },
    { 32, NONANTIALIASED_QUALITY, { { 2, 17, 2 }, { 1, 13, 2 }, { 1, 15, 0 }, { 2, 5, 1 }, { 0, 1, 7 }, { -5, 11, -6 } } },
    { 32, ANTIALIASED_QUALITY, { { 2, 17, 2 }, { 1, 14, 1 }, { 1, 15, 0 }, { 1, 6, 1 }, { 0, 1, 7 }, { -5, 11, -6 } } },
    { 32, CLEARTYPE_QUALITY, { { 2, 17, 2 }, { 1, 14, 1 }, { 1, 15, 0 }, { 1, 6, 1 }, { 0, 1, 7 }, { -5, 11, -6 } } },
    { 48, NONANTIALIASED_QUALITY, { { 3, 25, 3 }, { 2, 19, 3 }, { 1, 22, 1 }, { 3, 6, 3 }, { 0, 1, 11 }, { -7, 15, -8 } } },
    { 48, ANTIALIASED_QUALITY, { { 3, 25, 3 }, { 2, 19, 3 }, { 1, 22, 1 }, { 2, 8, 2 }, { 0, 1, 11 }, { -8, 17, -9 } } },
    { 50, NONANTIALIASED_QUALITY, { { 3, 26, 3 }, { 2, 20, 3 }, { 2, 22, 1 }, { 3, 7, 2 }, { 0, 1, 11 }, { -8, 17, -9 } } },
    { 50, ANTIALIASED_QUALITY, { { 3, 26, 3 }, { 2, 20, 3 }, { 1, 23, 1 }, { 2, 8, 2 }, { 0, 1, 11 }, { -8, 17, -9 } } },
    { 51, NONANTIALIASED_QUALITY, { { 3, 27, 2 }, { 2, 21, 2 }, { 2, 23, 0 }, { 3, 8, 1 }, { 0, 1, 11 }, { -8, 18, -10 } } },
    { 51, ANTIALIASED_QUALITY, { { 3, 27, 2 }, { 2, 21, 2 }, { 1, 24, 0 }, { 2, 9, 1 }, { 0, 1, 11 }, { -8, 18, -10 } } },
    { 64, NONANTIALIASED_QUALITY, { { 4, 33, 3 }, { 3, 25, 3 }, { 2, 29, 0 }, { 3, 10, 2 }, { 0, 1, 14 }, { -10, 22, -12 } } },
    { 64, ANTIALIASED_QUALITY, { { 4, 33, 3 }, { 2, 27, 2 }, { 2, 29, 0 }, { 3, 10, 2 }, { 0, 1, 14 }, { -10, 22, -12 } } },
    { 96, NONANTIALIASED_QUALITY, { { 6, 49, 5 }, { 4, 38, 5 }, { 3, 42, 1 }, { 5, 14, 4 }, { 0, 1, 21 }, { -14, 30, -16 } } },
    { 96, ANTIALIASED_QUALITY, { { 6, 49, 5 }, { 4, 38, 5 }, { 3, 42, 1 }, { 5, 14, 4 }, { 0, 1, 21 }, { -15, 32, -17 } } },
    { 101, ANTIALIASED_QUALITY, { { 6, 52, 5 }, { 4, 41, 3 }, { 3, 45, 0 }, { 5, 16, 3 }, { 0, 1, 22 }, { -15, 33, -18 } } },
    { 120, ANTIALIASED_QUALITY, { { 8, 61, 6 }, { 4, 49, 5 }, { 3, 54, 0 }, { 6, 18, 4 }, { 0, 1, 27 }, { -18, 39, -21 } } },
    { 200, NONANTIALIASED_QUALITY, { { 13, 100, 11 }, { 8, 78, 9 }, { 6, 87, 1 }, { 11, 27, 8 }, { 0, 1, 45 }, { -30, 64, -34 } } },
    { 200, ANTIALIASED_QUALITY, { { 13, 101, 10 }, { 8, 79, 8 }, { 6, 88, 0 }, { 10, 29, 7 }, { 0, 1, 45 }, { -30, 64, -34 } } },
};

static const BYTE s_Qualities[] = { DEFAULT_QUALITY, NONANTIALIASED_QUALITY, ANTIALIASED_QUALITY, CLEARTYPE_QUALITY };

#define CX_BITMAP 2600
#define CY_BITMAP 120

/* Loads Carlito for this process under RENAMED_FACE. The names in the file are UTF-16 with the high byte first. */
static HANDLE LoadRenamedFont(VOID)
{
    CHAR szPath[MAX_PATH];
    HANDLE hFile, hFont = NULL;
    DWORD cb, cbRead = 0, cFonts = 0, i, j;
    PBYTE pb;

    GetWindowsDirectoryA(szPath, MAX_PATH - 40);
    lstrcatA(szPath, "\\Fonts\\Carlito-Regular.ttf");
    hFile = CreateFileA(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;

    cb = GetFileSize(hFile, NULL);
    pb = HeapAlloc(GetProcessHeap(), 0, cb);
    if (pb && ReadFile(hFile, pb, cb, &cbRead, NULL) && cbRead == cb)
    {
        for (i = 0; i + 14 <= cb; i++)
        {
            for (j = 0; j < 14 && pb[i + j] == ((j & 1) ? "Carlito"[j / 2] : 0); j++)
                ;
            if (j == 14)
                pb[i + 1] = RENAMED_FACE[0];
        }
        hFont = AddFontMemResourceEx(pb, cb, NULL, &cFonts);
    }
    if (pb)
        HeapFree(GetProcessHeap(), 0, pb);
    CloseHandle(hFile);
    return hFont;
}

static HFONT CreateTestFont(INT Height, INT Weight, BYTE Quality)
{
    return CreateFontA(-Height, 0, 0, 0, Weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, Quality, DEFAULT_PITCH, RENAMED_FACE);
}

static VOID GetRegular(HDC hDC, INT Height, BYTE Quality, INT *pWidths, ABC *pAbc)
{
    HGDIOBJ hOld = SelectObject(hDC, CreateTestFont(Height, FW_NORMAL, Quality));
    UINT i;

    for (i = 0; i < CHAR_COUNT; i++)
    {
        pWidths[i] = -1;
        ZeroMemory(&pAbc[i], sizeof(pAbc[i]));
        ok(GetCharWidth32W(hDC, s_Chars[i], s_Chars[i], &pWidths[i]), "GetCharWidth32W failed\n");
        ok(GetCharABCWidthsW(hDC, s_Chars[i], s_Chars[i], &pAbc[i]), "GetCharABCWidthsW failed\n");
    }
    DeleteObject(SelectObject(hDC, hOld));
}

static VOID TestBoxes(HDC hDC, const BOLD_BOXES *pBoxes)
{
    INT Before[CHAR_COUNT], After[CHAR_COUNT];
    ABC AbcBefore[CHAR_COUNT], AbcAfter[CHAR_COUNT];
    UINT i, Other = 0;
    HGDIOBJ hOld;

    GetRegular(hDC, pBoxes->Height, pBoxes->Quality, Before, AbcBefore);

    hOld = SelectObject(hDC, CreateTestFont(pBoxes->Height, FW_HEAVY, pBoxes->Quality));
    for (i = 0; i < CHAR_COUNT; i++)
    {
        const ABC *pExpected = &pBoxes->abc[i];
        INT Width = -1, Expected = pExpected->abcA + (INT)pExpected->abcB + pExpected->abcC;
        ABC abc = { 0, 0, 0 };
        FLOAT flWidth = -1;

        /* Another version of the font has other widths: a regular character is a pixel narrower. A large one is about as
         * wide or wider than the bold one, by one pixel at most at these sizes. */
        if (Expected == 0 ? Before[i] != 0 :
            pBoxes->Height <= 50 ? Before[i] != Expected - 1 : abs(Before[i] - Expected) > 1)
        {
            Other++;
            continue;
        }

        ok(GetCharWidth32W(hDC, s_Chars[i], s_Chars[i], &Width), "GetCharWidth32W failed\n");
        ok(GetCharABCWidthsW(hDC, s_Chars[i], s_Chars[i], &abc), "GetCharABCWidthsW failed\n");
        ok(GetCharWidthFloatW(hDC, s_Chars[i], s_Chars[i], &flWidth), "GetCharWidthFloatW failed\n");
        ok(Width == Expected, "%d, quality %d, U+%04X: the width is %d, expected %d\n",
           pBoxes->Height, pBoxes->Quality, s_Chars[i], Width, Expected);
        ok(flWidth == Expected / 16.0f, "%d, quality %d, U+%04X: the width is %f sixteenths, expected %d\n",
           pBoxes->Height, pBoxes->Quality, s_Chars[i], flWidth * 16, Expected);
        ok(memcmp(&abc, pExpected, sizeof(abc)) == 0,
           "%d, quality %d, U+%04X: the ABC widths are %d, %u, %d, expected %d, %u, %d\n",
           pBoxes->Height, pBoxes->Quality, s_Chars[i], abc.abcA, abc.abcB, abc.abcC,
           pExpected->abcA, pExpected->abcB, pExpected->abcC);
    }
    DeleteObject(SelectObject(hDC, hOld));
    if (Other == CHAR_COUNT)
        skip("%d: Carlito is another font\n", pBoxes->Height);
    else if (Other)
        trace("%d, quality %d: %u regular characters have other widths\n", pBoxes->Height, pBoxes->Quality, Other);

    /* The regular font after the bold one: a cache must tell them apart */
    GetRegular(hDC, pBoxes->Height, pBoxes->Quality, After, AbcAfter);
    ok(memcmp(Before, After, sizeof(Before)) == 0 && memcmp(AbcBefore, AbcAfter, sizeof(AbcBefore)) == 0,
       "%d, quality %d: the regular widths changed\n", pBoxes->Height, pBoxes->Quality);
}

/* The emulated bold characters are a pixel wider than the regular ones, and each function says so */
static VOID TestAgreement(HDC hDC, INT Height, BYTE Quality, PVOID pvBits, PVOID pvDrawn, SIZE_T cbBits)
{
    static const MAT2 Identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    static const WCHAR Text[] = L"Handgloves Wimper 0123.";
    enum { TEXT_COUNT = sizeof(Text) / sizeof(Text[0]) - 1 };
    INT Regular[TEXT_COUNT], Bold[TEXT_COUNT], Steps[TEXT_COUNT], Total = 0;
    GLYPHMETRICS gm;
    HGDIOBJ hOld;
    ABC abc;
    SIZE Size;
    INT i;

    winetest_push_context("%d, quality %d", Height, Quality);

    hOld = SelectObject(hDC, CreateTestFont(Height, FW_NORMAL, Quality));
    for (i = 0; i < TEXT_COUNT; i++)
    {
        Regular[i] = -1;
        GetCharWidth32W(hDC, Text[i], Text[i], &Regular[i]);
    }
    DeleteObject(SelectObject(hDC, hOld));

    hOld = SelectObject(hDC, CreateTestFont(Height, FW_HEAVY, Quality));
    GetTextExtentExPointW(hDC, Text, TEXT_COUNT, 0, NULL, Steps, &Size);
    for (i = 0; i < TEXT_COUNT; i++)
    {
        Bold[i] = -1;
        GetCharWidth32W(hDC, Text[i], Text[i], &Bold[i]);
        Total += Bold[i];
        /* A large one can be as wide as the regular one */
        ok(Bold[i] == Regular[i] + 1 || (Height > 50 && Bold[i] == Regular[i]),
           "'%c' is %d wide, the regular one %d\n", Text[i], Bold[i], Regular[i]);
        ok(Steps[i] == Total, "The extent up to '%c' is %d, expected %d\n", Text[i], Steps[i], Total);
        GetCharABCWidthsW(hDC, Text[i], Text[i], &abc);
        ok(abc.abcA + (INT)abc.abcB + abc.abcC == Bold[i], "'%c': the ABC widths make %d, expected %d\n",
           Text[i], abc.abcA + (INT)abc.abcB + abc.abcC, Bold[i]);
        /* A space has no ink that could grow */
        ok(Text[i] != ' ' || (abc.abcA == 0 && abc.abcB == 1), "The box of the space is %d, %u\n", abc.abcA, abc.abcB);
        ZeroMemory(&gm, sizeof(gm));
        GetGlyphOutlineW(hDC, Text[i], GGO_METRICS, &gm, 0, NULL, &Identity);
        ok(gm.gmCellIncX == Bold[i], "'%c': the cell is %d wide, expected %d\n", Text[i], gm.gmCellIncX, Bold[i]);
    }
    ok(Size.cx == Total, "The extent is %ld, expected %d\n", Size.cx, Total);

    /* Drawing places the characters by the same widths, also when the extent is asked for after it */
    GdiFlush();
    memset(pvBits, 0xFF, cbBits);
    ExtTextOutW(hDC, 3, 3, 0, NULL, Text, TEXT_COUNT, NULL);
    GdiFlush();
    memcpy(pvDrawn, pvBits, cbBits);
    memset(pvBits, 0xFF, cbBits);
    ExtTextOutW(hDC, 3, 3, 0, NULL, Text, TEXT_COUNT, Bold);
    GdiFlush();
    ok(memcmp(pvDrawn, pvBits, cbBits) == 0, "Drawn at other places than with the widths as distances\n");
    GetTextExtentPoint32W(hDC, Text, TEXT_COUNT, &Size);
    ok(Size.cx == Total, "The extent after drawing is %ld, expected %d\n", Size.cx, Total);
    DeleteObject(SelectObject(hDC, hOld));

    winetest_pop_context();
}

/* Characters that are as wide as the regular ones: large ones, and those of a DC in which everything is twice as large,
 * where the pixel is only half a unit */
static VOID TestSameWidths(HDC hDC)
{
    static const struct
    {
        INT Height, Scale;
        const WCHAR *Text;
    } Samples[] = { { 64, 1, L"Hai" }, { 20, 2, L"Hai " } };
    XFORM xform = { 1, 0, 0, 1, 0, 0 };
    INT Regular, Bold;
    HGDIOBJ hOld;
    UINT i, j;

    ok(SetGraphicsMode(hDC, GM_ADVANCED) != 0, "SetGraphicsMode failed\n");
    for (i = 0; i < ARRAYSIZE(Samples); i++)
    {
        xform.eM11 = xform.eM22 = (FLOAT)Samples[i].Scale;
        ok(SetWorldTransform(hDC, &xform), "SetWorldTransform failed\n");
        for (j = 0; Samples[i].Text[j]; j++)
        {
            WCHAR ch = Samples[i].Text[j];

            Regular = Bold = -1;
            hOld = SelectObject(hDC, CreateTestFont(Samples[i].Height, FW_NORMAL, ANTIALIASED_QUALITY));
            GetCharWidth32W(hDC, ch, ch, &Regular);
            DeleteObject(SelectObject(hDC, hOld));
            hOld = SelectObject(hDC, CreateTestFont(Samples[i].Height, FW_HEAVY, ANTIALIASED_QUALITY));
            GetCharWidth32W(hDC, ch, ch, &Bold);
            DeleteObject(SelectObject(hDC, hOld));
            ok(Bold > 0 && Bold == Regular, "%d times %d: '%c' is %d wide, the regular one %d\n",
               Samples[i].Height, Samples[i].Scale, ch, Bold, Regular);
        }
    }
    ModifyWorldTransform(hDC, NULL, MWT_IDENTITY);
    SetGraphicsMode(hDC, GM_COMPATIBLE);
}

/* On a page that is scaled, turned or flipped a character is wider by a pixel of the device, not by a unit of the page */
static VOID TestPages(HDC hDC)
{
    static const WCHAR Text[] = L"Hagi H";
    static const struct
    {
        const CHAR *Name;
        FLOAT eM11, eM12, eM21, eM22;
        INT Height, Steps[6];
    } Pages[] =
    {
        { "half", 0.5f, 0, 0, 0.5f, 9, { 8, 14, 20, 24, 28, 36 } },
        { "one and a half", 1.5f, 0, 0, 1.5f, 20, { 13, 23, 33, 39, 44, 57 } },
        { "twice", 2, 0, 0, 2, 13, { 9, 15, 22, 25, 29, 37 } },
        { "wide", 2, 0, 0, 1, 40, { 26, 45, 65, 74, 84, 109 } },
        { "high", 1, 0, 0, 2, 20, { 13, 24, 34, 40, 46, 59 } },
        { "mirrored", -1, 0, 0, 1, 32, { 21, 37, 53, 61, 69, 90 } },
        { "upside down", 1, 0, 0, -1, 40, { 26, 46, 66, 76, 86, 112 } },
        { "turned round", -1, 0, 0, -1, 13, { 9, 16, 23, 27, 31, 40 } },
        { "turned 90", 0, 1, -1, 0, 20, { 13, 24, 34, 40, 46, 59 } },
        { "turned 30", 0.8660254f, 0.5f, -0.5f, 0.8660254f, 40, { 26, 46, 66, 76, 86, 112 } },
        { "skewed", 1, 0, 0.5f, 1, 20, { 13, 24, 34, 40, 46, 59 } },
    };
    INT Steps[6], Regular;
    HGDIOBJ hOld;
    POINT pt;
    SIZE Size;
    UINT i, j;

    ok(SetGraphicsMode(hDC, GM_ADVANCED) != 0, "SetGraphicsMode failed\n");
    SetTextAlign(hDC, TA_UPDATECP);
    for (i = 0; i < ARRAYSIZE(Pages); i++)
    {
        XFORM xform = { Pages[i].eM11, Pages[i].eM12, Pages[i].eM21, Pages[i].eM22, CX_BITMAP / 2, CY_BITMAP / 2 };

        /* Another version of the font has other widths */
        ModifyWorldTransform(hDC, NULL, MWT_IDENTITY);
        hOld = SelectObject(hDC, CreateTestFont(32, FW_NORMAL, ANTIALIASED_QUALITY));
        GetTextExtentPoint32W(hDC, Text, 6, &Size);
        Regular = Size.cx;
        DeleteObject(SelectObject(hDC, hOld));
        if (Regular != 84)
        {
            skip("Carlito is another font\n");
            break;
        }

        ok(SetWorldTransform(hDC, &xform), "SetWorldTransform failed\n");
        hOld = SelectObject(hDC, CreateTestFont(Pages[i].Height, FW_BOLD, ANTIALIASED_QUALITY));
        memset(Steps, 0, sizeof(Steps));
        GetTextExtentExPointW(hDC, Text, 6, 0, NULL, Steps, &Size);
        for (j = 0; j < 6; j++)
        {
            ok(Steps[j] == Pages[i].Steps[j], "%s: the extent of %u characters is %d, expected %d\n",
               Pages[i].Name, j + 1, Steps[j], Pages[i].Steps[j]);
        }
        MoveToEx(hDC, 0, 0, NULL);
        TextOutW(hDC, 0, 0, Text, 6);
        GetCurrentPositionEx(hDC, &pt);
        ok(pt.x == Pages[i].Steps[5] && pt.y == 0, "%s: the text ends at %ld,%ld, expected %d,0\n",
           Pages[i].Name, pt.x, pt.y, Pages[i].Steps[5]);
        DeleteObject(SelectObject(hDC, hOld));
    }
    SetTextAlign(hDC, 0);
    ModifyWorldTransform(hDC, NULL, MWT_IDENTITY);
    SetGraphicsMode(hDC, GM_COMPATIBLE);
}

static HANDLE LoadResourceFont(PCSTR Name)
{
    HMODULE hModule = GetModuleHandleW(NULL);
    HRSRC hResource = FindResourceA(hModule, Name, MAKEINTRESOURCEA(10)); /* RT_RCDATA */
    HGLOBAL hData = hResource ? LoadResource(hModule, hResource) : NULL;
    DWORD cFonts = 0;

    return hData ? AddFontMemResourceEx(LockResource(hData), SizeofResource(hModule, hResource), NULL, &cFonts) : NULL;
}

/* Every glyph of these fonts is one box. The outlines of "Box Glyphs" are TrueType ones without glyph programs: a character
 * is the exact width, rounded, and one pixel wide, a large one too. Those of "Box Glyphs Cff" are CFF ones: characters of
 * these sizes are as wide as the regular ones. */
static VOID TestOtherOutlines(HDC hDC)
{
    static const struct
    {
        PCSTR Face;
        INT Height, Widths[CHAR_COUNT];
    } Samples[] =
    {
        { "Box Glyphs", 9, { 7, 5, 5, 3, 3, 0 } },
        { "Box Glyphs", 13, { 9, 7, 7, 4, 4, 0 } },
        { "Box Glyphs", 20, { 14, 11, 11, 6, 6, 0 } },
        { "Box Glyphs", 50, { 33, 26, 25, 12, 14, 0 } },
        { "Box Glyphs", 51, { 34, 26, 26, 13, 14, 0 } },
        { "Box Glyphs", 54, { 36, 28, 27, 13, 15, 0 } },
        { "Box Glyphs", 101, { 66, 51, 50, 24, 27, 0 } },
        { "Box Glyphs", 200, { 129, 100, 97, 47, 52, 0 } },
        { "Box Glyphs Cff", 12, { 8, 6, 6, 3, 3, 0 } },
        { "Box Glyphs Cff", 14, { 9, 7, 7, 3, 4, 0 } },
        { "Box Glyphs Cff", 20, { 13, 10, 10, 5, 5, 0 } },
        { "Box Glyphs Cff", 26, { 17, 13, 13, 6, 7, 0 } },
    };
    HANDLE hPlain = LoadResourceFont("BoxGlyphs.ttf"), hCff = LoadResourceFont("BoxGlyphsCff.otf");
    INT Steps[CHAR_COUNT], Width, Total;
    HGDIOBJ hOld;
    SIZE Size;
    UINT i, j;

    ok(hPlain != NULL && hCff != NULL, "The fonts did not load\n");
    for (i = 0; hPlain && hCff && i < ARRAYSIZE(Samples); i++)
    {
        BOOL bCff = (strcmp(Samples[i].Face, "Box Glyphs Cff") == 0);

        hOld = SelectObject(hDC, CreateFontA(-Samples[i].Height, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                             DEFAULT_PITCH, Samples[i].Face));
        memset(Steps, 0, sizeof(Steps));
        ok(GetTextExtentExPointW(hDC, s_Chars, CHAR_COUNT, 0, NULL, Steps, &Size), "GetTextExtentExPointW failed\n");
        for (j = 0, Total = 0; j < CHAR_COUNT; j++)
        {
            Width = -1;
            GetCharWidth32W(hDC, s_Chars[j], s_Chars[j], &Width);
            ok(Width == Samples[i].Widths[j], "%s %d, U+%04X: the width is %d, expected %d\n",
               Samples[i].Face, Samples[i].Height, s_Chars[j], Width, Samples[i].Widths[j]);
            Total += Samples[i].Widths[j];
            /* Up to the space, which a combining mark follows here */
            if (!bCff && j < 4)
            {
                ok(Steps[j] == Total, "%s %d: the extent of %u characters is %d, expected %d\n",
                   Samples[i].Face, Samples[i].Height, j + 1, Steps[j], Total);
            }
        }
        DeleteObject(SelectObject(hDC, hOld));
    }
    if (hPlain)
        RemoveFontMemResourceEx(hPlain);
    if (hCff)
        RemoveFontMemResourceEx(hCff);
}

START_TEST(EmulatedBoldWidths)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX_BITMAP, -CY_BITMAP, 1, 32, BI_RGB } };
    static const INT Heights[] = { 9, 10, 11, 12, 13, 15, 16, 19, 20, 24, 27, 32, 36, 40, 48, 50, 51, 64, 96 };
    const SIZE_T cbBits = CX_BITMAP * CY_BITMAP * 4;
    PVOID pvBits = NULL, pvDrawn;
    HANDLE hRenamed;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    HDC hDC;
    UINT i, q;

    hRenamed = LoadRenamedFont();
    if (!hRenamed)
    {
        skip("Carlito-Regular.ttf is not installed\n");
        return;
    }

    hDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    pvDrawn = HeapAlloc(GetProcessHeap(), 0, cbBits);
    ok(hBitmap != NULL && pvDrawn != NULL, "No bitmap\n");
    if (hBitmap && pvDrawn)
    {
        hOld = SelectObject(hDC, hBitmap);

        for (i = 0; i < ARRAYSIZE(s_Boxes); i++)
            TestBoxes(hDC, &s_Boxes[i]);

        for (i = 0; i < ARRAYSIZE(Heights); i++)
        {
            for (q = 0; q < ARRAYSIZE(s_Qualities); q++)
                TestAgreement(hDC, Heights[i], s_Qualities[q], pvBits, pvDrawn, cbBits);
        }

        TestSameWidths(hDC);
        TestPages(hDC);
        TestOtherOutlines(hDC);

        SelectObject(hDC, hOld);
    }

    if (pvDrawn)
        HeapFree(GetProcessHeap(), 0, pvDrawn);
    if (hBitmap)
        DeleteObject(hBitmap);
    DeleteDC(hDC);
    RemoveFontMemResourceEx(hRenamed);
}
