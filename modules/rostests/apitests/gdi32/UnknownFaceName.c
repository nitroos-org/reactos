/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for the font of a face name that no font has
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The answers do not depend on the order in which the fonts are installed */
static const LONG s_Heights[] = { 0, -11, -13, 16, -40 };
static const BYTE s_Families[] = { FF_SWISS, FF_MODERN, FF_SCRIPT, FF_DECORATIVE };
static const BYTE s_Pitches[] = { DEFAULT_PITCH, FIXED_PITCH, VARIABLE_PITCH };

typedef struct
{
    LONG Weight;
    BYTE Italic;
    BYTE OutPrecision;
} REQUEST_KIND;

/* The kinds of requests that the rules for unknown names cover */
static const REQUEST_KIND s_Kinds[] =
{
    { FW_DONTCARE, FALSE, OUT_DEFAULT_PRECIS },
    { FW_NORMAL, FALSE, OUT_DEFAULT_PRECIS },
    { FW_BOLD, FALSE, OUT_DEFAULT_PRECIS },
    { FW_DONTCARE, TRUE, OUT_DEFAULT_PRECIS },
    { FW_NORMAL, TRUE, OUT_DEFAULT_PRECIS },
    { FW_DONTCARE, FALSE, OUT_TT_PRECIS },
};

static REQUEST_KIND s_Kind; /* All 0: nothing but the charset, the pitch and family, and the height */

static void
GetFace(HDC hdc, const LOGFONTW *plf, WCHAR *Face, INT cchFace)
{
    HFONT hFont = CreateFontIndirectW(plf);
    HGDIOBJ hOld;
    INT ret;

    Face[0] = UNICODE_NULL;
    ok(hFont != NULL, "CreateFontIndirectW failed\n");
    if (!hFont)
        return;
    hOld = SelectObject(hdc, hFont);
    ret = GetTextFaceW(hdc, cchFace, Face);
    ok(ret > 0, "'%S' charset %u pf %02x height %ld: no face\n",
       plf->lfFaceName, plf->lfCharSet, plf->lfPitchAndFamily, plf->lfHeight);
    SelectObject(hdc, hOld);
    DeleteObject(hFont);
}

static void
InitLogFont(LOGFONTW *plf, const WCHAR *Name, BYTE CharSet, BYTE PitchAndFamily, LONG Height)
{
    ZeroMemory(plf, sizeof(*plf));
    plf->lfHeight = Height;
    plf->lfCharSet = CharSet;
    plf->lfPitchAndFamily = PitchAndFamily;
    plf->lfWeight = s_Kind.Weight;
    plf->lfItalic = s_Kind.Italic;
    plf->lfOutPrecision = s_Kind.OutPrecision;
    lstrcpynW(plf->lfFaceName, Name, _countof(plf->lfFaceName));
}

/* Equal: the face is Expected; otherwise: it is any other one */
static void
CheckFace(HDC hdc, BYTE CharSet, BYTE PitchAndFamily, LONG Height, const WCHAR *Expected, BOOL Equal)
{
    LOGFONTW lf;
    WCHAR Face[LF_FACESIZE];

    InitLogFont(&lf, L"invalid", CharSet, PitchAndFamily, Height);
    GetFace(hdc, &lf, Face, _countof(Face));
    ok((lstrcmpiW(Face, Expected) == 0) == Equal, "weight %ld italic %u precision %u charset %u pf %02x height %ld: '%S', expected %s'%S'\n",
       s_Kind.Weight, s_Kind.Italic, s_Kind.OutPrecision, CharSet, PitchAndFamily, Height, Face, Equal ? "" : "not ", Expected);
}

static void
Test_UnknownName(HDC hdc)
{
    static const BYTE CharSets[] = { TURKISH_CHARSET, BALTIC_CHARSET, EASTEUROPE_CHARSET };
    UINT h, c, p, f;

    for (h = 0; h < _countof(s_Heights); ++h)
    {
        LONG Height = s_Heights[h];

        for (c = 0; c < _countof(CharSets); ++c)
        {
            /* The family decides, whatever pitch is asked for */
            for (p = 0; p < _countof(s_Pitches); ++p)
                CheckFace(hdc, CharSets[c], FF_MODERN | s_Pitches[p], Height, L"Courier New", TRUE);
            CheckFace(hdc, CharSets[c], FF_ROMAN | DEFAULT_PITCH, Height, L"Times New Roman", TRUE);
            CheckFace(hdc, CharSets[c], FF_ROMAN | VARIABLE_PITCH, Height, L"Times New Roman", TRUE);
            /* ... but no font of the roman family has a fixed pitch: Windows answers Consolas */
            CheckFace(hdc, CharSets[c], FF_ROMAN | FIXED_PITCH, Height, L"Times New Roman", FALSE);
        }

        /* Symbol fonts: Symbol has the roman family, Wingdings has none */
        for (p = 0; p < _countof(s_Pitches); ++p)
        {
            for (f = 0; f < _countof(s_Families); ++f)
                CheckFace(hdc, SYMBOL_CHARSET, s_Families[f] | s_Pitches[p], Height, L"Wingdings", TRUE);
            CheckFace(hdc, SYMBOL_CHARSET, FF_ROMAN | s_Pitches[p], Height, L"Symbol", TRUE);
        }
    }

    /* ANSI: Windows has a bitmap font with a fixed pitch for some heights, not for these */
    for (h = 0; h < 2; ++h)
    {
        LONG Height = h ? -40 : -11;

        for (c = 0; c < 2; ++c)
        {
            BYTE CharSet = c ? DEFAULT_CHARSET : ANSI_CHARSET;

            CheckFace(hdc, CharSet, FF_DONTCARE | FIXED_PITCH, Height, L"Courier New", TRUE);
            CheckFace(hdc, CharSet, FF_MODERN | DEFAULT_PITCH, Height, L"Courier New", TRUE);
            for (f = 0; f < _countof(s_Families); ++f)
                CheckFace(hdc, CharSet, s_Families[f] | FIXED_PITCH, Height, L"Courier New", TRUE);
        }
    }
}

static void
Test_Kinds(HDC hdc)
{
    static const BYTE CharSets[] = { TURKISH_CHARSET, VIETNAMESE_CHARSET, EASTEUROPE_CHARSET };
    UINT k, h, c, p, f;

    for (k = 0; k < _countof(s_Kinds); ++k)
    {
        s_Kind = s_Kinds[k];

        for (h = 0; h < 2; ++h)
        {
            LONG Height = h ? -13 : 0;

            for (c = 0; c < _countof(CharSets); ++c)
            {
                for (p = 0; p < _countof(s_Pitches); ++p)
                    CheckFace(hdc, CharSets[c], FF_MODERN | s_Pitches[p], Height, L"Courier New", TRUE);
                CheckFace(hdc, CharSets[c], FF_ROMAN | DEFAULT_PITCH, Height, L"Times New Roman", TRUE);
                CheckFace(hdc, CharSets[c], FF_ROMAN | VARIABLE_PITCH, Height, L"Times New Roman", TRUE);
                CheckFace(hdc, CharSets[c], FF_ROMAN | FIXED_PITCH, Height, L"Times New Roman", FALSE);
            }

            for (p = 0; p < _countof(s_Pitches); ++p)
            {
                CheckFace(hdc, SYMBOL_CHARSET, FF_ROMAN | s_Pitches[p], Height, L"Symbol", TRUE);
                for (f = 0; f < _countof(s_Families) && s_Kind.Weight != FW_BOLD; ++f)
                    CheckFace(hdc, SYMBOL_CHARSET, s_Families[f] | s_Pitches[p], Height, L"Wingdings", TRUE);
            }
            /* Windows answers Wingdings. Marlett has the weight, but its glyphs are parts of window frames. */
            if (s_Kind.Weight == FW_BOLD)
                CheckFace(hdc, SYMBOL_CHARSET, FF_SWISS | VARIABLE_PITCH, Height, L"Marlett", FALSE);

            /* Without a weight, Windows has bitmap fonts */
            for (c = 0; c < 2 && s_Kind.Weight != FW_DONTCARE; ++c)
            {
                BYTE CharSet = c ? DEFAULT_CHARSET : ANSI_CHARSET;

                CheckFace(hdc, CharSet, FF_ROMAN | DEFAULT_PITCH, Height, L"Times New Roman", TRUE);
                CheckFace(hdc, CharSet, FF_ROMAN | VARIABLE_PITCH, Height, L"Times New Roman", TRUE);
                CheckFace(hdc, CharSet, FF_DONTCARE | FIXED_PITCH, Height, L"Courier New", TRUE);
                CheckFace(hdc, CharSet, FF_MODERN | DEFAULT_PITCH, Height, L"Courier New", TRUE);
                for (f = 0; f < _countof(s_Families); ++f)
                    CheckFace(hdc, CharSet, s_Families[f] | FIXED_PITCH, Height, L"Courier New", TRUE);
            }
        }
    }

    ZeroMemory(&s_Kind, sizeof(s_Kind));
}

/*
 * The rules are for unknown names only. A request with the name of an installed font that does not fit, or without a
 * name, gets the same face as with OUT_OUTLINE_PRECIS, which the rules are not applied to. Windows has bitmap fonts,
 * for which the precision makes a difference.
 */
static void
Test_OtherNames(HDC hdc)
{
    static const WCHAR *Names[] = { L"Arial", L"Tahoma", L"Wingdings", L"Marlett", L"Times New Roman", L"" };
    static const BYTE CharSets[] = { ANSI_CHARSET, DEFAULT_CHARSET, SYMBOL_CHARSET, TURKISH_CHARSET, ARABIC_CHARSET,
                                     EASTEUROPE_CHARSET, OEM_CHARSET };
    static const BYTE Families[] = { FF_DONTCARE, FF_ROMAN, FF_SWISS, FF_MODERN };
    UINT n, c, p, f;
    LOGFONTW lf;
    WCHAR Face[LF_FACESIZE], Reference[LF_FACESIZE];

    for (n = 0; n < _countof(Names); ++n)
    {
        for (c = 0; c < _countof(CharSets); ++c)
        {
            for (p = 0; p < _countof(s_Pitches); ++p)
            {
                for (f = 0; f < _countof(Families); ++f)
                {
                    InitLogFont(&lf, Names[n], CharSets[c], Families[f] | s_Pitches[p], -13);
                    GetFace(hdc, &lf, Face, _countof(Face));
                    lf.lfOutPrecision = OUT_OUTLINE_PRECIS;
                    GetFace(hdc, &lf, Reference, _countof(Reference));
                    ok(lstrcmpiW(Face, Reference) == 0,
                       "'%S' weight %ld italic %u precision %u charset %u pf %02x: '%S', expected '%S'\n",
                       lf.lfFaceName, s_Kind.Weight, s_Kind.Italic, s_Kind.OutPrecision, lf.lfCharSet,
                       lf.lfPitchAndFamily, Face, Reference);
                }
            }
        }
    }
}

START_TEST(UnknownFaceName)
{
    HDC hdc = CreateCompatibleDC(NULL);
    UINT k;

    ok(hdc != NULL, "CreateCompatibleDC failed\n");
    if (!hdc)
        return;

    Test_UnknownName(hdc);
    Test_Kinds(hdc);
    if (is_reactos())
    {
        for (k = 0; k < _countof(s_Kinds); ++k)
        {
            s_Kind = s_Kinds[k];
            Test_OtherNames(hdc);
        }
    }
    else
        skip("Known and empty names are compared on ReactOS only\n");

    DeleteDC(hdc);
}
