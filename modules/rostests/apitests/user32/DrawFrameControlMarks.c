/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DrawFrameControl draws check boxes and radio buttons with whole pixels of the system colors
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The parts are characters of a font. Read on Windows 10 (19045) with ClearType on: they are not smoothed, no pixel
 * is a mix of two colors.
 */

#include "precomp.h"

#define SIZE_BITMAP 40
#define SIZE_MARK 13 /* the size that was read on Windows */

static DWORD PixelFromColor(COLORREF Color)
{
    return (GetRValue(Color) << 16) | (GetGValue(Color) << 8) | GetBValue(Color);
}

static BOOL IsExpectedPixel(DWORD Pixel, COLORREF Back)
{
    static const INT s_Colors[] =
    {
        COLOR_BTNSHADOW, COLOR_BTNHIGHLIGHT, COLOR_3DDKSHADOW, COLOR_3DLIGHT, COLOR_WINDOW, COLOR_BTNFACE,
        COLOR_WINDOWFRAME, COLOR_WINDOWTEXT
    };
    UINT i;

    if (Pixel == PixelFromColor(Back))
        return TRUE;
    for (i = 0; i < ARRAYSIZE(s_Colors); i++)
    {
        if (Pixel == PixelFromColor(GetSysColor(s_Colors[i])))
            return TRUE;
    }
    return FALSE;
}

START_TEST(DrawFrameControlMarks)
{
    static const struct
    {
        UINT State;
        PCSTR pszName;
    } s_States[] =
    {
        { DFCS_BUTTONRADIO, "radio" },
        { DFCS_BUTTONRADIO | DFCS_CHECKED, "radio checked" },
        { DFCS_BUTTONRADIO | DFCS_FLAT, "radio flat" },
        { DFCS_BUTTONRADIO | DFCS_MONO, "radio mono" },
        { DFCS_BUTTONRADIO | DFCS_INACTIVE, "radio inactive" },
        { DFCS_BUTTONCHECK | DFCS_CHECKED, "check checked" },
    };
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), SIZE_BITMAP, -SIZE_BITMAP, 1, 32, BI_RGB } };
    UINT iState, iBack, i, cMixed, cDrawn;
    DWORD *pBits, Pixel, FirstMixed;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    HDC hDC;

    hDC = CreateCompatibleDC(NULL);
    hBitmap = CreateDIBSection(hDC, &bmi, DIB_RGB_COLORS, (PVOID *)&pBits, NULL, 0);
    ok(hBitmap != NULL, "CreateDIBSection failed\n");
    if (!hBitmap)
    {
        DeleteDC(hDC);
        return;
    }
    hOld = SelectObject(hDC, hBitmap);

    for (iState = 0; iState < ARRAYSIZE(s_States); iState++)
    {
        for (iBack = 0; iBack < 2; iBack++)
        {
            COLORREF Back = iBack ? GetSysColor(COLOR_BTNFACE) : RGB(255, 255, 255);
            RECT rc = { 0, 0, SIZE_BITMAP, SIZE_BITMAP };
            HBRUSH hBrush = CreateSolidBrush(Back);

            FillRect(hDC, &rc, hBrush);
            DeleteObject(hBrush);
            SetRect(&rc, 4, 4, 4 + SIZE_MARK, 4 + SIZE_MARK);
            ok(DrawFrameControl(hDC, &rc, DFC_BUTTON, s_States[iState].State), "%s: DrawFrameControl failed\n",
               s_States[iState].pszName);
            GdiFlush();

            cMixed = cDrawn = 0;
            FirstMixed = 0;
            for (i = 0; i < SIZE_BITMAP * SIZE_BITMAP; i++)
            {
                Pixel = pBits[i] & 0xFFFFFF;
                if (Pixel != PixelFromColor(Back))
                    cDrawn++;
                if (!IsExpectedPixel(Pixel, Back) && cMixed++ == 0)
                    FirstMixed = Pixel;
            }
            ok(cDrawn > 20, "%s on %06lx: only %u pixels drawn\n", s_States[iState].pszName, PixelFromColor(Back),
               cDrawn);
            ok(cMixed == 0, "%s on %06lx: %u of %u pixels are mixed colors, the first is %06lx\n",
               s_States[iState].pszName, PixelFromColor(Back), cMixed, cDrawn, FirstMixed);
        }
    }

    SelectObject(hDC, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hDC);
}
