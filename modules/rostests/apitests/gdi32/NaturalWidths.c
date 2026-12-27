/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The widths of the glyphs at CLEARTYPE_NATURAL_QUALITY, and that every function agrees on them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The widths of the table were read on Windows 10 (19045). There the exact width of a glyph is rounded to 1/64 pixel,
 * then to 1/16 pixel, then to a whole pixel, and that of a glyph with CFF outlines to a whole pixel at once; all other
 * qualities round the hinted one. That is so with ClearType and with gray smoothing. An emulated slant changes nothing,
 * an emulated weight adds a pixel. On a memory DC with less than 16 bits per pixel, as one without a bitmap of its own
 * is, and on an information DC the widths are those of the other qualities.
 *
 * The expected values hold for these files of media/fonts, whose widths that Windows was asked for: Carlito-Regular.ttf
 * and Carlito-Bold.ttf (version 1.104), Caladea-Regular.ttf (1.001), SourceSansPro-Regular.ttf (2.020), pala.ttf
 * (1.103), tahomabd.ttf (0.021) and NotoSansKR-Regular.otf (2.004). Another font of the same name is skipped, by its
 * design widths.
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
    { "Noto Sans KR", FW_NORMAL,  9, 'A',  5,  5 }, /* exactly 5.472 */
    { "Noto Sans KR", FW_NORMAL, 13, 'H',  9,  9 },
    { "Noto Sans KR", FW_NORMAL, 24, 'M', 19, 19 },
    { "Noto Sans KR", FW_NORMAL, 34, 'm', 31, 31 },
};

/* On a memory DC with less than 16 bits per pixel and on an information DC: the same at both qualities */
static const WIDTH_SAMPLE s_LowDepthSamples[] =
{
    { "Carlito", FW_NORMAL,  9, 'e',  4,  4 },
    { "Carlito", FW_NORMAL, 11, 'e',  5,  5 },
    { "Carlito", FW_NORMAL, 13, 'e',  6,  6 },
    { "Carlito", FW_NORMAL, 20, 'H', 12, 12 },
};

/* The same characters on a memory DC with 16, 24 or 32 bits per pixel, and on the screen with any number of them */
static const WIDTH_SAMPLE s_HighDepthSamples[] =
{
    { "Carlito", FW_NORMAL,  9, 'e',  4,  5 },
    { "Carlito", FW_NORMAL, 11, 'e',  5,  6 },
    { "Carlito", FW_NORMAL, 13, 'e',  6,  7 },
    { "Carlito", FW_NORMAL, 20, 'H', 12, 13 },
};

/* A copy of Carlito under this name has no bold and no italic font: both are emulated */
#define RENAMED_FACE "Varlito"

/* Other qualities get other widths from the hints of some of these fonts, and from bitmaps that Tahoma can have */
static const struct
{
    PCSTR pszFace;
    INT Weight;
    INT Em;
    INT DesignTotal; /* the sum of the design widths of the characters 0x21 to 0x7E */
    BOOL bCff;
} s_Faces[] =
{
    { "Carlito", FW_NORMAL, 2048, 91602, FALSE },
    { "Carlito", FW_BOLD, 2048, 93764, FALSE },
    { "Caladea", FW_NORMAL, 1000, 46108, FALSE },
    { "Source Sans Pro", FW_NORMAL, 1000, 45283, FALSE },
    { "Palatino Linotype", FW_NORMAL, 1000, 50895, FALSE },
    { "Tahoma", FW_BOLD, 2048, 119706, FALSE },
    { "Noto Sans KR", FW_NORMAL, 1000, 50574, TRUE },
    { RENAMED_FACE, FW_NORMAL, 2048, 91602, FALSE },
};

#define FIRST_CHAR 0x21
#define CHAR_COUNT (0x7F - FIRST_CHAR)

#define CX_BITMAP 2600
#define CY_BITMAP 60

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

static HFONT SelectFont(HDC hDC, PCSTR pszFace, INT Height, INT Weight, BOOL bItalic, BYTE Quality, HFONT *phOld)
{
    CHAR szFace[LF_FACESIZE] = "";
    HFONT hFont = CreateFontA(-Height, 0, 0, 0, Weight, bItalic, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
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
static BOOL GetDesignWidths(HDC hDC, PCSTR pszFace, INT Weight, INT *pDesign, INT *pEm, BOOL *pbCff)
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

    hFont = SelectFont(hDC, pszFace, s_Faces[iFace].Em, Weight, FALSE, CLEARTYPE_QUALITY, &hOld);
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
    *pbCff = s_Faces[iFace].bCff;
    return otm.otmEMSquare == (UINT)s_Faces[iFace].Em && Total == s_Faces[iFace].DesignTotal;
}

static VOID TestSamples(HDC hDC, PCSTR pszWhere, const WIDTH_SAMPLE *pSamples, INT cSamples)
{
    HFONT hFont, hOld;
    INT i, Pass, Width, Em, Design[CHAR_COUNT];
    BOOL bCff;

    for (i = 0; i < cSamples; i++)
    {
        const WIDTH_SAMPLE *pSample = &pSamples[i];

        if (!GetDesignWidths(hDC, pSample->pszFace, pSample->Weight, Design, &Em, &bCff))
        {
            skip("%s weight %d is not installed, or is another font\n", pSample->pszFace, pSample->Weight);
            continue;
        }

        /* Each quality twice: what one leaves in a cache is not the answer for the other */
        for (Pass = 0; Pass < 4; Pass++)
        {
            BYTE Quality = (Pass & 1) ? CLEARTYPE_NATURAL_QUALITY : CLEARTYPE_QUALITY;
            INT Expected = (Pass & 1) ? pSample->NaturalWidth : pSample->Width;

            hFont = SelectFont(hDC, pSample->pszFace, pSample->Height, pSample->Weight, FALSE, Quality, &hOld);
            ok(hFont != NULL, "%s %d: not selected\n", pSample->pszFace, pSample->Height);
            if (!hFont)
                break;
            Width = -1;
            GetCharWidth32W(hDC, pSample->Char, pSample->Char, &Width);
            ok(Width == Expected, "%s: %s %d weight %d quality %d: '%c' is %d wide, expected %d\n", pszWhere,
               pSample->pszFace, pSample->Height, pSample->Weight, Quality, pSample->Char, Width, Expected);
            SelectObject(hDC, hOld);
            DeleteObject(hFont);
        }
    }
}

/* Every function gives the width that the rule makes of the width in design units. Request is the weight asked for:
 * the font of the weight Weight is all there is for it. */
static VOID TestFace(HDC hDC, PCSTR pszFace, INT Weight, INT Request, BOOL bItalic, PVOID pvBits, SIZE_T cbBits)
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
    BOOL bCff, bEmulated = (Request != Weight || bItalic);

    if (!GetDesignWidths(hDC, pszFace, Weight, Design, &Em, &bCff))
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
        hFont = SelectFont(hDC, pszFace, Height, Request, bItalic, CLEARTYPE_NATURAL_QUALITY, &hOld);
        if (!hFont)
            break;
        cHeights++;
        GetCharWidth32W(hDC, FIRST_CHAR, FIRST_CHAR + CHAR_COUNT - 1, Widths);
        GetCharABCWidthsW(hDC, FIRST_CHAR, FIRST_CHAR + CHAR_COUNT - 1, abc);
        GetTextExtentExPointW(hDC, Text, CHAR_COUNT, 0, NULL, Steps, &Size);
        for (i = 0, Total = 0; i < CHAR_COUNT; i++)
        {
            if (bCff)
            {
                Expected[i] = (Design[i] * Height * 2 + Em) / (2 * Em);
            }
            else
            {
                Expected[i] = (Design[i] * Height * 128 + Em) / (2 * Em);
                Expected[i] = ((Expected[i] + 2) / 4 + 8) / 16;
            }
            if (Request != Weight)
                Expected[i]++;
            if (Widths[i] != Expected[i] && cRule++ < 5)
                ok(0, "%s %d: '%c' is %d wide, expected %d\n", pszFace, Height, Text[i], Widths[i], Expected[i]);

            Total += Expected[i];
            ZeroMemory(&gm, sizeof(gm));
            GetGlyphOutlineW(hDC, Text[i], GGO_METRICS, &gm, 0, NULL, &Identity);
            /* What these two say about an emulated style was not measured */
            if (bEmulated)
            {
                abc[i].abcC = Expected[i] - abc[i].abcA - (INT)abc[i].abcB;
                gm.gmCellIncX = Expected[i];
            }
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
    ok(cRule == 0, "%s weight %d italic %d: %d of %d widths are not the natural ones\n", pszFace, Request, bItalic,
       cRule, cHeights * CHAR_COUNT);
    ok(cAgree == 0, "%s weight %d italic %d: %d of %d widths differ between the functions\n", pszFace, Request, bItalic,
       cAgree, cHeights * CHAR_COUNT);
}

/* The setting of the user is not stored, and is put back at the end */
static VOID TestSmoothing(HDC hDC)
{
    static const struct
    {
        PCSTR pszName;
        BOOL bSmoothing;
        UINT Type;
    } Modes[] =
    {
        { "Gray smoothing", TRUE, FE_FONTSMOOTHINGSTANDARD },
        { "ClearType", TRUE, FE_FONTSMOOTHINGCLEARTYPE },
    };
    INT i;

    for (i = 0; i < (INT)ARRAYSIZE(Modes); i++)
    {
        SystemParametersInfoW(SPI_SETFONTSMOOTHINGTYPE, 0, UlongToPtr(Modes[i].Type), 0);
        SystemParametersInfoW(SPI_SETFONTSMOOTHING, Modes[i].bSmoothing, NULL, 0);
        TestSamples(hDC, Modes[i].pszName, s_Samples, 7);
    }
}

/* A screen DC has the natural widths also with 8 bits per pixel, a bitmap compatible with it only with 16 and more */
static VOID TestScreen(VOID)
{
    HDC hDC = GetDC(NULL), hDCMem = CreateCompatibleDC(hDC);
    HBITMAP hBitmap = CreateCompatibleBitmap(hDC, 50, 50);
    HGDIOBJ hOld = SelectObject(hDCMem, hBitmap);
    BITMAP bm;

    TestSamples(hDC, "screen", s_HighDepthSamples, ARRAYSIZE(s_HighDepthSamples));
    ok(GetObjectW(hBitmap, sizeof(bm), &bm) == sizeof(bm), "GetObjectW failed\n");
    if (bm.bmBitsPixel >= 16)
        TestSamples(hDCMem, "compatible bitmap", s_HighDepthSamples, ARRAYSIZE(s_HighDepthSamples));
    else
        TestSamples(hDCMem, "compatible bitmap", s_LowDepthSamples, ARRAYSIZE(s_LowDepthSamples));
    SelectObject(hDCMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDCMem);
    ReleaseDC(NULL, hDC);
}

/* The depth of the bitmap decides which widths a font of CLEARTYPE_NATURAL_QUALITY has on a memory DC */
static VOID TestSurfaces(VOID)
{
    static const WORD Depths[] = { 4, 8, 16, 24, 32 };
    struct
    {
        BITMAPINFOHEADER bmiHeader;
        RGBQUAD bmiColors[256];
    } bmi;
    CHAR szName[32];
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    PVOID pvBits;
    HDC hDC;
    INT i;

    hDC = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    TestSamples(hDC, "information DC", s_LowDepthSamples, ARRAYSIZE(s_LowDepthSamples));
    DeleteDC(hDC);

    hDC = CreateCompatibleDC(NULL);
    TestSamples(hDC, "no bitmap", s_LowDepthSamples, ARRAYSIZE(s_LowDepthSamples));
    for (i = 0; i < (INT)ARRAYSIZE(Depths); i++)
    {
        ZeroMemory(&bmi, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = bmi.bmiHeader.biHeight = 50;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = Depths[i];
        hBitmap = CreateDIBSection(hDC, (PBITMAPINFO)&bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
        ok(hBitmap != NULL, "%u bpp: CreateDIBSection failed\n", Depths[i]);
        if (!hBitmap)
            continue;
        hOld = SelectObject(hDC, hBitmap);
        sprintf(szName, "%u bpp", Depths[i]);
        if (Depths[i] < 16)
            TestSamples(hDC, szName, s_LowDepthSamples, ARRAYSIZE(s_LowDepthSamples));
        else
            TestSamples(hDC, szName, s_HighDepthSamples, ARRAYSIZE(s_HighDepthSamples));
        SelectObject(hDC, hOld);
        DeleteObject(hBitmap);
    }
    DeleteDC(hDC);
}

START_TEST(NaturalWidths)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX_BITMAP, -CY_BITMAP, 1, 32, BI_RGB } };
    BOOL bSmoothing = FALSE;
    UINT Type = 0, i;
    HANDLE hRenamed;
    HBITMAP hBitmap, hBilevel;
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

    hRenamed = LoadRenamedFont();

    TestSamples(hDC, "32 bpp", s_Samples, ARRAYSIZE(s_Samples));
    for (i = 0; i < ARRAYSIZE(s_Faces); i++)
    {
        TestFace(hDC, s_Faces[i].pszFace, s_Faces[i].Weight, s_Faces[i].Weight, FALSE, pvBits,
                 CX_BITMAP * CY_BITMAP * 4);
    }
    TestFace(hDC, RENAMED_FACE, FW_NORMAL, FW_HEAVY, FALSE, pvBits, CX_BITMAP * CY_BITMAP * 4);
    TestFace(hDC, RENAMED_FACE, FW_NORMAL, FW_NORMAL, TRUE, pvBits, CX_BITMAP * CY_BITMAP * 4);
    TestFace(hDC, RENAMED_FACE, FW_NORMAL, FW_HEAVY, TRUE, pvBits, CX_BITMAP * CY_BITMAP * 4);

    hBilevel = CreateBitmap(100, 100, 1, 1, NULL);
    SelectObject(hDC, hBilevel);
    TestSamples(hDC, "1 bpp", s_LowDepthSamples, ARRAYSIZE(s_LowDepthSamples));
    SelectObject(hDC, hBitmap);
    DeleteObject(hBilevel);
    TestSurfaces();
    TestScreen();

    /* ClearType was on, and is on after it */
    TestSmoothing(hDC);

    if (hRenamed)
        RemoveFontMemResourceEx(hRenamed);
    SelectObject(hDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
