/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test ClearType text under a scaling mapping mode
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 265
#define CY 100

/* The number of pixels that are not a shade of gray */
static int
DrawAndCount(int quality, int height, BOOL mapped)
{
    static const WCHAR text[] = L"1,234,567.50 Item 4,321,098.75";
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, CY, 1, 32, BI_RGB } };
    DWORD *bits;
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    HFONT font = CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, quality,
                             FF_SWISS | VARIABLE_PITCH, L"Tahoma");
    int i, colored = 0, ink = 0;

    SelectObject(hdc, bitmap);
    PatBlt(hdc, 0, 0, CX, CY, WHITENESS);
    if (mapped)
    {
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1275, 1650, NULL);
        SetViewportExtEx(hdc, 265, 343, NULL);
    }
    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    ok(ExtTextOutW(hdc, mapped ? 71 : 15, mapped ? 73 : 15, 0, NULL, text, lstrlenW(text), NULL),
       "ExtTextOutW failed: %lu\n", GetLastError());
    GdiFlush();

    for (i = 0; i < CX * CY; i++)
    {
        BYTE b = bits[i] & 0xff, g = (bits[i] >> 8) & 0xff, r = (bits[i] >> 16) & 0xff;

        if (r != g || g != b)
            colored++;
        if (r < 255 || g < 255 || b < 255)
            ink++;
    }
    ok(ink != 0, "nothing was drawn\n");

    DeleteDC(hdc);
    DeleteObject(bitmap);
    DeleteObject(font);
    return colored;
}

START_TEST(TextMappedClearType)
{
    int colored;

    colored = DrawAndCount(CLEARTYPE_QUALITY, -9, FALSE);
    if (colored == 0)
    {
        skip("No ClearType text here\n");
        return;
    }

    /* 41 logical units through 265:1275 are 9 pixels again */
    colored = DrawAndCount(CLEARTYPE_QUALITY, -41, TRUE);
    ok(colored != 0, "mapped text is gray\n");

    colored = DrawAndCount(ANTIALIASED_QUALITY, -41, TRUE);
    ok(colored == 0, "antialiased text has %d colored pixels\n", colored);
}
