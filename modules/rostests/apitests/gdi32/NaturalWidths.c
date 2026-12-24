/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The widths of the glyphs at CLEARTYPE_NATURAL_QUALITY, and that every function agrees on them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The widths of the table were read on Windows 10 (19045) with ClearType on. There the exact width of a glyph is
 * rounded to 1/64 pixel, then to 1/16 pixel, then to a whole pixel; all other qualities round the hinted one.
 *
 * The expected values hold for these files of media/fonts, whose widths that Windows was asked for: Carlito-Regular.ttf
 * and Carlito-Bold.ttf (version 1.104), Caladea-Regular.ttf (1.001), SourceSansPro-Regular.ttf (2.020), pala.ttf
 * (1.103) and tahomabd.ttf (0.021). Another font of the same name is skipped, by its design widths.
 */

#include "precomp.h"

typedef struct
{
    PCSTR pszFace;
    INT Weight;
    INT Height;
    WCHAR Char;
    INT Width;        /* at CLEARTYPE_QUALITY */
    INT NaturalWidth; /* at CLEARTYPE_NATURAL_QUALITY */
} WIDTH_SAMPLE;

static const WIDTH_SAMPLE s_Samples[] =
{
    { "Carlito", FW_NORMAL,  9, 'e',  4,  5 },
    { "Carlito", FW_NORMAL, 11, 'e',  5,  6 },
    { "Carlito", FW_NORMAL, 12, 'H',  7,  8 },
    { "Carlito", FW_NORMAL, 13, 'L',  5,  6 },
    { "Carlito", FW_NORMAL, 15, 'G',  9, 10 },
    { "Carlito", FW_NORMAL, 21, 'v',  9, 10 },
    { "Carlito", FW_NORMAL, 32, 'W', 28, 29 },
    { "Carlito", FW_BOLD,   11, 'f',  3,  4 },
    { "Carlito", FW_BOLD,   13, 'U',  8,  9 },
    { "Carlito", FW_BOLD,   16, 'V',  9, 10 },
    { "Carlito", FW_BOLD,   24, 'Q', 16, 17 },
    { "Caladea", FW_NORMAL,  9, 'w',  6,  7 },
    { "Caladea", FW_NORMAL, 13, 'c',  5,  6 },
    { "Caladea", FW_NORMAL, 24, 'U', 16, 17 },
    { "Caladea", FW_NORMAL, 32, 'u', 17, 18 },
};

/* Other qualities get other widths from the hints of some of these fonts, and from bitmaps that Tahoma can have */
static const struct
{
    PCSTR pszFace;
    INT Weight;
    INT Em;
    INT DesignTotal; /* the sum of the design widths of the characters 0x21 to 0x7E */
} s_Faces[] =
{
    { "Carlito", FW_NORMAL, 2048, 91602 },
    { "Carlito", FW_BOLD, 2048, 93764 },
    { "Caladea", FW_NORMAL, 1000, 46108 },
    { "Source Sans Pro", FW_NORMAL, 1000, 45283 },
    { "Palatino Linotype", FW_NORMAL, 1000, 50895 },
    { "Tahoma", FW_BOLD, 2048, 119706 },
};

#define FIRST_CHAR 0x21
#define CHAR_COUNT (0x7F - FIRST_CHAR)

#define CX_BITMAP 2600
#define CY_BITMAP 60

static HFONT SelectFont(HDC hDC, PCSTR pszFace, INT Height, INT Weight, BYTE Quality, HFONT *phOld)
{
    CHAR szFace[LF_FACESIZE] = "";
    HFONT hFont = CreateFontA(-Height, 0, 0, 0, Weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, Quality, DEFAULT_PITCH, pszFace);

    *phOld = SelectObject(hDC, hFont);
    GetTextFaceA(hDC, ARRAYSIZE(szFace), szFace);
    if (lstrcmpiA(szFace, pszFace) == 0)
        return hFont;

    SelectObject(hDC, *phOld);
    DeleteObject(hFont);
    return NULL;
}

/* The design widths of a face, if it is the font file that the expected values hold for */
static BOOL GetDesignWidths(HDC hDC, PCSTR pszFace, INT Weight, INT *pDesign, INT *pEm)
{
    OUTLINETEXTMETRICW otm;
    HFONT hFont, hOld;
    INT i, iFace, Total = 0;

    for (iFace = 0; iFace < (INT)ARRAYSIZE(s_Faces); iFace++)
    {
        if (strcmp(s_Faces[iFace].pszFace, pszFace) == 0 && s_Faces[iFace].Weight == Weight)
            break;
    }
    if (iFace == (INT)ARRAYSIZE(s_Faces))
        return FALSE;

    hFont = SelectFont(hDC, pszFace, s_Faces[iFace].Em, Weight, CLEARTYPE_QUALITY, &hOld);
    if (!hFont)
        return FALSE;

    otm.otmSize = sizeof(otm);
    otm.otmEMSquare = 0;
    GetOutlineTextMetricsW(hDC, sizeof(otm), &otm);
    ZeroMemory(pDesign, CHAR_COUNT * sizeof(*pDesign));
    GetCharWidth32W(hDC, FIRST_CHAR, FIRST_CHAR + CHAR_COUNT - 1, pDesign);
    SelectObject(hDC, hOld);
    DeleteObject(hFont);

    for (i = 0; i < CHAR_COUNT; i++)
        Total += pDesign[i];
    *pEm = s_Faces[iFace].Em;
    return otm.otmEMSquare == (UINT)s_Faces[iFace].Em && Total == s_Faces[iFace].DesignTotal;
}

static VOID TestSamples(HDC hDC)
{
    HFONT hFont, hOld;
    INT i, Pass, Width, Em, Design[CHAR_COUNT];

    for (i = 0; i < (INT)ARRAYSIZE(s_Samples); i++)
    {
        const WIDTH_SAMPLE *pSample = &s_Samples[i];

        if (!GetDesignWidths(hDC, pSample->pszFace, pSample->Weight, Design, &Em))
        {
            skip("%s weight %d is not installed, or is another font\n", pSample->pszFace, pSample->Weight);
            continue;
        }

        /* Each quality twice: what one leaves in a cache is not the answer for the other */
        for (Pass = 0; Pass < 4; Pass++)
        {
            BYTE Quality = (Pass & 1) ? CLEARTYPE_NATURAL_QUALITY : CLEARTYPE_QUALITY;
            INT Expected = (Pass & 1) ? pSample->NaturalWidth : pSample->Width;

            hFont = SelectFont(hDC, pSample->pszFace, pSample->Height, pSample->Weight, Quality, &hOld);
            ok(hFont != NULL, "%s %d: not selected\n", pSample->pszFace, pSample->Height);
            if (!hFont)
                break;
            Width = -1;
            GetCharWidth32W(hDC, pSample->Char, pSample->Char, &Width);
            ok(Width == Expected, "%s %d weight %d quality %d: '%c' is %d wide, expected %d\n", pSample->pszFace,
               pSample->Height, pSample->Weight, Quality, pSample->Char, Width, Expected);
            SelectObject(hDC, hOld);
            DeleteObject(hFont);
        }
    }
}

/* Every function gives the width that the rule makes of the width in design units */
static VOID TestFace(HDC hDC, PCSTR pszFace, INT Weight, PVOID pvBits, SIZE_T cbBits)
{
    static const MAT2 Identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
    INT Design[CHAR_COUNT], Widths[CHAR_COUNT], Steps[CHAR_COUNT], Expected[CHAR_COUNT];
    ABC abc[CHAR_COUNT];
    WCHAR Text[CHAR_COUNT];
    GLYPHMETRICS gm;
    HFONT hFont, hOld;
    INT i, Height, Em, Total, cRule = 0, cAgree = 0, cHeights = 0;
    PVOID pvDrawn;
    SIZE Size;

    if (!GetDesignWidths(hDC, pszFace, Weight, Design, &Em))
    {
        skip("%s weight %d is not installed, or is another font\n", pszFace, Weight);
        return;
    }

    pvDrawn = HeapAlloc(GetProcessHeap(), 0, cbBits);
    ok(pvDrawn != NULL, "HeapAlloc failed\n");
    if (!pvDrawn)
        return;

    for (i = 0; i < CHAR_COUNT; i++)
        Text[i] = FIRST_CHAR + i;

    for (Height = 8; Height <= 40; Height++)
    {
        hFont = SelectFont(hDC, pszFace, Height, Weight, CLEARTYPE_NATURAL_QUALITY, &hOld);
        if (!hFont)
            break;
        cHeights++;
        GetCharWidth32W(hDC, FIRST_CHAR, FIRST_CHAR + CHAR_COUNT - 1, Widths);
        GetCharABCWidthsW(hDC, FIRST_CHAR, FIRST_CHAR + CHAR_COUNT - 1, abc);
        GetTextExtentExPointW(hDC, Text, CHAR_COUNT, 0, NULL, Steps, &Size);
        for (i = 0, Total = 0; i < CHAR_COUNT; i++)
        {
            Expected[i] = (Design[i] * Height * 128 + Em) / (2 * Em);
            Expected[i] = ((Expected[i] + 2) / 4 + 8) / 16;
            if (Widths[i] != Expected[i] && cRule++ < 5)
                ok(0, "%s %d: '%c' is %d wide, expected %d\n", pszFace, Height, Text[i], Widths[i], Expected[i]);

            Total += Expected[i];
            ZeroMemory(&gm, sizeof(gm));
            GetGlyphOutlineW(hDC, Text[i], GGO_METRICS, &gm, 0, NULL, &Identity);
            if ((abc[i].abcA + (INT)abc[i].abcB + abc[i].abcC != Expected[i] || Steps[i] != Total ||
                 gm.gmCellIncX != Expected[i]) && cAgree++ < 5)
            {
                ok(0, "%s %d: '%c' is %d wide, the ABC widths make %d, GetGlyphOutline says %d; the extent up to it is "
                   "%d, expected %d\n", pszFace, Height, Text[i], Expected[i],
                   abc[i].abcA + (INT)abc[i].abcB + abc[i].abcC, gm.gmCellIncX, Steps[i], Total);
            }
        }
        ok(Size.cx == Total, "%s %d: the extent is %ld, expected %d\n", pszFace, Height, Size.cx, Total);

        /* Drawing places the glyphs by the same widths, also when the extent is asked for after it */
        GdiFlush();
        memset(pvBits, 0xFF, cbBits);
        ExtTextOutW(hDC, 3, 3, 0, NULL, Text, CHAR_COUNT, NULL);
        GdiFlush();
        memcpy(pvDrawn, pvBits, cbBits);
        memset(pvBits, 0xFF, cbBits);
        ExtTextOutW(hDC, 3, 3, 0, NULL, Text, CHAR_COUNT, Expected);
        GdiFlush();
        ok(memcmp(pvDrawn, pvBits, cbBits) == 0, "%s %d: drawn at other places than with the widths as distances\n",
           pszFace, Height);
        GetTextExtentPoint32W(hDC, Text, CHAR_COUNT, &Size);
        ok(Size.cx == Total, "%s %d: the extent after drawing is %ld, expected %d\n", pszFace, Height, Size.cx, Total);

        SelectObject(hDC, hOld);
        DeleteObject(hFont);
    }
    HeapFree(GetProcessHeap(), 0, pvDrawn);
    ok(cHeights == 33, "%s: %d heights\n", pszFace, cHeights);
    ok(cRule == 0, "%s: %d of %d widths are not the natural ones\n", pszFace, cRule, cHeights * CHAR_COUNT);
    ok(cAgree == 0, "%s: %d of %d widths differ between the functions\n", pszFace, cAgree, cHeights * CHAR_COUNT);
}

START_TEST(NaturalWidths)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX_BITMAP, -CY_BITMAP, 1, 32, BI_RGB } };
    BOOL bSmoothing = FALSE;
    UINT Type = 0, i;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    PVOID pvBits;
    HDC hDC;

    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &bSmoothing, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &Type, 0);
    if (!bSmoothing || Type != FE_FONTSMOOTHINGCLEARTYPE)
    {
        skip("ClearType is off (smoothing %d, type %u)\n", bSmoothing, Type);
        return;
    }

    hDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    ok(hBitmap != NULL, "CreateDIBSection failed\n");
    if (!hBitmap)
    {
        DeleteDC(hDC);
        return;
    }
    hOld = SelectObject(hDC, hBitmap);

    TestSamples(hDC);
    for (i = 0; i < ARRAYSIZE(s_Faces); i++)
        TestFace(hDC, s_Faces[i].pszFace, s_Faces[i].Weight, pvBits, CX_BITMAP * CY_BITMAP * 4);

    SelectObject(hDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
