/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Text in a script that the selected face lacks is drawn from another face when it is analysed
 *              with SSA_LINK | SSA_FALLBACK (the flags of the edit control), not left blank
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>
#include <usp10.h>
#include <stdio.h>

#include "wine/test.h"

#define BMP_W 300
#define BMP_H 40

static const WCHAR armenian[] = { 0x0540, 0x0561, 0x0575, 0x0565, 0x0580, 0x0565, 0x0576, 0 };
static const WCHAR *faces[] = { L"Arial", L"Tahoma", L"Segoe UI", L"Verdana", L"Times New Roman", L"Cascadia Mono", L"Consolas", NULL };

static int ink_of_analysis(HDC dc, DWORD *bits, const WCHAR *text, DWORD flags)
{
    SCRIPT_STRING_ANALYSIS ssa = NULL;
    int i, n = 0;
    HRESULT hr;

    for (i = 0; i < BMP_W * BMP_H; i++)
        bits[i] = 0xffffff;
    hr = ScriptStringAnalyse(dc, text, lstrlenW(text), 3 * lstrlenW(text) / 2 + 16, -1, flags,
                             0, NULL, NULL, NULL, NULL, NULL, &ssa);
    ok(hr == S_OK, "ScriptStringAnalyse failed with %08lx\n", hr);
    if (hr == S_OK)
    {
        hr = ScriptStringOut(ssa, 4, 4, 0, NULL, 0, 0, FALSE);
        ok(hr == S_OK, "ScriptStringOut failed with %08lx\n", hr);
        ScriptStringFree(&ssa);
    }
    GdiFlush();
    for (i = 0; i < BMP_W * BMP_H; i++)
        if ((bits[i] & 0xffffff) != 0xffffff)
            n++;
    return n;
}

START_TEST(usp10_fallback)
{
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), BMP_W, BMP_H, 1, 32 } };
    DWORD *bits = NULL;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0), old_bmp;
    int f, tested = 0;

    old_bmp = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, 0);

    for (f = 0; faces[f]; f++)
    {
        LOGFONTW lf = { 0 };
        WCHAR actual[LF_FACESIZE];
        WORD gi[16];
        HFONT font, old_font;
        DWORD got;
        int ink;

        lf.lfHeight = -13;
        lf.lfCharSet = DEFAULT_CHARSET;
        lstrcpyW(lf.lfFaceName, faces[f]);
        font = CreateFontIndirectW(&lf);
        old_font = SelectObject(dc, font);
        GetTextFaceW(dc, LF_FACESIZE, actual);
        got = GetGlyphIndicesW(dc, armenian, lstrlenW(armenian), gi, GGI_MARK_NONEXISTING_GLYPHS);
        if (!lstrcmpiW(actual, faces[f]) && got == (DWORD)lstrlenW(armenian) && gi[0] == 0xffff && gi[3] == 0xffff)
        {
            tested++;
            ink = ink_of_analysis(dc, bits, armenian, SSA_LINK | SSA_FALLBACK | SSA_GLYPHS);
            ok(ink > 0, "%ls: Armenian text drawn blank with SSA_LINK | SSA_FALLBACK\n", faces[f]);
        }
        SelectObject(dc, old_font);
        DeleteObject(font);
    }
    if (!tested)
        skip("every face has Armenian glyphs or is not installed\n");

    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
}
