/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Text of ordinary size is drawn the same before and after a text with a very large glyph
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 1100
#define CY 1100
#define SMALL_CX 320
#define SMALL_CY 80

static DWORD *s_pBits;
static DWORD s_Before[SMALL_CX * SMALL_CY];

static void
Clear(void)
{
    LONG i;

    GdiFlush();
    for (i = 0; i < CX * CY; i++)
        s_pBits[i] = 0x00FFFFFF;
}

static BOOL
DrawSmallText(HDC hdc)
{
    HFONT hfont, hold;
    BOOL ret1, ret2;

    hfont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial");
    ok(hfont != NULL, "CreateFont failed\n");
    if (!hfont)
        return FALSE;
    hold = SelectObject(hdc, hfont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    ret1 = TextOutW(hdc, 4, 4, L"The quick brown fox jumps over the lazy dog", 43);
    ret2 = TextOutW(hdc, 4, 36, L"PACK MY BOX WITH FIVE DOZEN LIQUOR JUGS 0123456789", 50);
    SelectObject(hdc, hold);
    DeleteObject(hfont);
    ok(ret1 && ret2, "TextOut of the ordinary text failed (%d, %d)\n", ret1, ret2);
    GdiFlush();
    return ret1 && ret2;
}

static BOOL
DrawLargeGlyphs(HDC hdc, int height)
{
    HFONT hfont, hold;
    BOOL ret1, ret2;

    hfont = CreateFontW(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial");
    ok(hfont != NULL, "CreateFont of the large font failed\n");
    if (!hfont)
        return FALSE;
    hold = SelectObject(hdc, hfont);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));
    ret1 = TextOutW(hdc, 0, 0, L"W", 1);
    ret2 = TextOutW(hdc, 0, 0, L"g", 1);
    SelectObject(hdc, hold);
    DeleteObject(hfont);
    /* What a system does with a glyph of this size is not part of the contract: only the result is shown */
    trace("TextOut of the glyphs of %d pixels: %d, %d\n", height, ret1, ret2);
    GdiFlush();
    return ret1 && ret2;
}

static BOOL
SameAsBefore(void)
{
    LONG x, y;

    for (y = 0; y < SMALL_CY; y++)
        for (x = 0; x < SMALL_CX; x++)
            if (s_pBits[y * CX + x] != s_Before[y * SMALL_CX + x])
                return FALSE;
    return TRUE;
}

START_TEST(GlyphCacheLarge)
{
    HDC hdcScreen = GetDC(NULL), hdc;
    BITMAPINFO bmi;
    HBITMAP hbm, hbmOld;
    LONG x, y;
    int i;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = CX;
    bmi.bmiHeader.biHeight = -CY;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    hdc = CreateCompatibleDC(hdcScreen);
    hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, (void **)&s_pBits, NULL, 0);
    ok(hdc != NULL && hbm != NULL && s_pBits != NULL, "no DIB section\n");
    if (!hdc || !hbm || !s_pBits)
        goto done;
    hbmOld = SelectObject(hdc, hbm);

    Clear();
    if (!DrawSmallText(hdc))
        goto cleanup;
    for (y = 0; y < SMALL_CY; y++)
        for (x = 0; x < SMALL_CX; x++)
            s_Before[y * SMALL_CX + x] = s_pBits[y * CX + x];

    /* The same text again gives the same pixels, whether the glyphs come from a cache or not */
    Clear();
    DrawSmallText(hdc);
    ok(SameAsBefore(), "the text differs when it is drawn a second time\n");

    /* A glyph of 1500 pixels holds about 1.5 MB, one of 3000 pixels several megabytes */
    for (i = 0; i < 3; i++)
    {
        Clear();
        DrawLargeGlyphs(hdc, 1500);

        Clear();
        DrawSmallText(hdc);
        ok(SameAsBefore(), "the text differs after a glyph of 1500 pixels was drawn (round %d)\n", i);

        Clear();
        DrawLargeGlyphs(hdc, 3000);

        Clear();
        DrawSmallText(hdc);
        ok(SameAsBefore(), "the text differs after a glyph of 3000 pixels was drawn (round %d)\n", i);
    }

cleanup:
    SelectObject(hdc, hbmOld);
done:
    if (hbm)
        DeleteObject(hbm);
    if (hdc)
        DeleteDC(hdc);
    ReleaseDC(NULL, hdcScreen);
}
