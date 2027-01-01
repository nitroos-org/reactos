/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text asked for in "Small Fonts" is not wider than in that font
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Programs switch to "Small Fonts" for very small text and lay it out for its widths. A font that stands in
 * for it has to have its name, about its height, and must not be wider. Narrower is allowed here.
 * The heights and widths are those of Windows 10 at 96 dpi.
 */
static const struct
{
    INT Height;
    INT Weight;
    INT tmHeight;
    INT Number; /* width of "1,074.00" */
} s_Cases[] =
{
    {  -8, FW_NORMAL, 10, 31 }, {  -8, FW_BOLD, 10, 39 },
    {  -9, FW_NORMAL, 11, 32 }, {  -9, FW_BOLD, 11, 40 },
    { -10, FW_NORMAL, 12, 40 }, { -10, FW_BOLD, 12, 48 },
    { -11, FW_NORMAL, 13, 40 }, { -11, FW_BOLD, 13, 48 },
    { -12, FW_NORMAL, 13, 40 }, { -12, FW_BOLD, 13, 48 },
};

static VOID Select(HDC hdc, INT Height, INT Weight, BYTE CharSet, TEXTMETRICW *ptm, PWSTR Face, SIZE *pNumber)
{
    HFONT hFont = CreateFontW(Height, 0, 0, 0, Weight, FALSE, FALSE, FALSE, CharSet, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, PROOF_QUALITY, VARIABLE_PITCH | FF_SWISS, L"Small Fonts");
    HGDIOBJ hOld = SelectObject(hdc, hFont);

    GetTextMetricsW(hdc, ptm);
    GetTextFaceW(hdc, LF_FACESIZE, Face);
    GetTextExtentPoint32W(hdc, L"1,074.00", 8, pNumber);
    SelectObject(hdc, hOld);
    DeleteObject(hFont);
}

START_TEST(SmallFontsWidth)
{
    HDC hdc = CreateCompatibleDC(NULL);
    WCHAR Face[LF_FACESIZE];
    TEXTMETRICW tm;
    SIZE Number;
    UINT i;

    if (GetDeviceCaps(hdc, LOGPIXELSY) != 96)
    {
        skip("The expected sizes are those at 96 dpi\n");
        DeleteDC(hdc);
        return;
    }

    for (i = 0; i < _countof(s_Cases); i++)
    {
        Select(hdc, s_Cases[i].Height, s_Cases[i].Weight, ANSI_CHARSET, &tm, Face, &Number);
        ok(!_wcsicmp(Face, L"Small Fonts"), "%d/%d: face %S\n", s_Cases[i].Height, s_Cases[i].Weight, Face);
        ok(abs(tm.tmHeight - s_Cases[i].tmHeight) <= 1, "%d/%d: height %ld, expected about %d\n",
           s_Cases[i].Height, s_Cases[i].Weight, tm.tmHeight, s_Cases[i].tmHeight);
        ok(Number.cx <= s_Cases[i].Number + 2, "%d/%d: the number is %ld wide, expected at most %d\n",
           s_Cases[i].Height, s_Cases[i].Weight, Number.cx, s_Cases[i].Number + 2);
    }

    /* The font has no symbols: such a request gets a symbol font */
    Select(hdc, -10, FW_NORMAL, SYMBOL_CHARSET, &tm, Face, &Number);
    ok(tm.tmCharSet == SYMBOL_CHARSET, "charset %d\n", tm.tmCharSet);
    ok(_wcsicmp(Face, L"Small Fonts") != 0, "face %S\n", Face);

    DeleteDC(hdc);
}
