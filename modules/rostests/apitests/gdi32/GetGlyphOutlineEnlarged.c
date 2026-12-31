/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for GetGlyphOutline with a small font that is enlarged by a matrix
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The black and white picture of an enlarged glyph has the edges of the gray one: where a straight
 * edge crosses a pixel, the center of the pixel is inside when more than half of it is covered.
 * Only the few pixels with a corner in them can be different. */
static void TestShape(HDC hDC, LONG lfHeight, SHORT nScale, LONG nCorners)
{
    static const WCHAR s_szChars[] = L"%/@ANX";
    const UINT uMono = GGO_BITMAP | GGO_UNHINTED, uGray = GGO_GRAY8_BITMAP | GGO_UNHINTED;
    MAT2 mat = { {0,0}, {0,0}, {0,0}, {0,0} };
    LOGFONTW lf;
    HFONT hFont;
    HGDIOBJ hFontOld;
    SIZE_T i;

    mat.eM11.value = mat.eM22.value = nScale;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = lfHeight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(lf.lfFaceName, L"Arial", _countof(lf.lfFaceName));
    hFont = CreateFontIndirectW(&lf);
    ok(hFont != NULL, "hFont was NULL\n");
    hFontOld = SelectObject(hDC, hFont);

    for (i = 0; s_szChars[i]; ++i)
    {
        GLYPHMETRICS gmMono, gmGray;
        DWORD cbMono, cbGray;
        LPBYTE pbMono, pbGray;
        LONG x, y, cx, cy, cxPitchMono, cxPitchGray, nMissing = 0, nExtra = 0, nEdge = 0;

        cbMono = GetGlyphOutlineW(hDC, s_szChars[i], uMono, &gmMono, 0, NULL, &mat);
        cbGray = GetGlyphOutlineW(hDC, s_szChars[i], uGray, &gmGray, 0, NULL, &mat);
        if (cbMono == GDI_ERROR || cbGray == GDI_ERROR || !cbMono || !cbGray)
        {
            ok(FALSE, "%d times, U+%04X: sizes 0x%lX, 0x%lX\n", nScale, s_szChars[i], cbMono, cbGray);
            continue;
        }

        pbMono = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbMono);
        pbGray = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbGray);
        if (!pbMono || !pbGray)
        {
            skip("No memory\n");
            if (pbMono) HeapFree(GetProcessHeap(), 0, pbMono);
            if (pbGray) HeapFree(GetProcessHeap(), 0, pbGray);
            break;
        }

        cbMono = GetGlyphOutlineW(hDC, s_szChars[i], uMono, &gmMono, cbMono, pbMono, &mat);
        cbGray = GetGlyphOutlineW(hDC, s_szChars[i], uGray, &gmGray, cbGray, pbGray, &mat);
        ok(cbMono != GDI_ERROR && cbGray != GDI_ERROR, "%d times, U+%04X: no picture\n", nScale, s_szChars[i]);

        cx = gmMono.gmBlackBoxX;
        cy = gmMono.gmBlackBoxY;
        if (cx != (LONG)gmGray.gmBlackBoxX || cy != (LONG)gmGray.gmBlackBoxY ||
            gmMono.gmptGlyphOrigin.x != gmGray.gmptGlyphOrigin.x ||
            gmMono.gmptGlyphOrigin.y != gmGray.gmptGlyphOrigin.y)
        {
            skip("%d times, U+%04X: the two pictures have another place\n", nScale, s_szChars[i]);
            cx = cy = 0;
        }

        cxPitchMono = (cx + 31) / 32 * 4;
        cxPitchGray = (cx + 3) / 4 * 4;
        for (y = 0; y < cy; ++y)
        {
            for (x = 0; x < cx; ++x)
            {
                /* 0 to 64 */
                BYTE bCovered = pbGray[y * cxPitchGray + x];
                BOOL bSet = (pbMono[y * cxPitchMono + x / 8] >> (7 - x % 8)) & 1;

                nEdge += (bCovered > 0 && bCovered < 64);
                nMissing += (bCovered >= 40 && !bSet);
                nExtra += (bCovered <= 24 && bSet);
            }
        }

        if (cx)
        {
            ok(nEdge > 50, "%d times, U+%04X: only %ld pixels on the edges\n", nScale, s_szChars[i], nEdge);
            ok(nMissing + nExtra <= nCorners, "%d times, U+%04X, %ldx%ld: %ld pixels missing, %ld too many\n",
               nScale, s_szChars[i], cx, cy, nMissing, nExtra);
        }

        HeapFree(GetProcessHeap(), 0, pbMono);
        HeapFree(GetProcessHeap(), 0, pbGray);
    }

    SelectObject(hDC, hFontOld);
    DeleteObject(hFont);
}

START_TEST(GetGlyphOutlineEnlarged)
{
    HDC hDC = CreateCompatibleDC(NULL);

    TestShape(hDC, -23, 16, 10);
    TestShape(hDC, -16, 400, 10);
    DeleteDC(hDC);
}
