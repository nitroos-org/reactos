/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test ClearType text under a scaling mapping mode
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define CX 265
#define CY 100

typedef enum
{
    ScaleNone,
    ScaleMapped,
    ScaleMappedAdvanced,
    ScaleWorld
} SCALE;

/* The number of pixels that are not a shade of gray */
static int
DrawAndCount(int quality, int height, SCALE scale)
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
    if (scale == ScaleMappedAdvanced || scale == ScaleWorld)
        SetGraphicsMode(hdc, GM_ADVANCED);
    if (scale == ScaleWorld)
    {
        XFORM xform = { 265.0f / 1275, 0, 0, 343.0f / 1650, 0, 0 };

        ok(SetWorldTransform(hdc, &xform), "SetWorldTransform failed: %lu\n", GetLastError());
    }
    if (scale == ScaleMapped || scale == ScaleMappedAdvanced)
    {
        SetMapMode(hdc, MM_ANISOTROPIC);
        SetWindowExtEx(hdc, 1275, 1650, NULL);
        SetViewportExtEx(hdc, 265, 343, NULL);
    }
    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    ok(ExtTextOutW(hdc, scale ? 71 : 15, scale ? 73 : 15, 0, NULL, text, lstrlenW(text), NULL),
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

    colored = DrawAndCount(CLEARTYPE_QUALITY, -9, ScaleNone);
    if (colored == 0)
    {
        skip("No ClearType text here\n");
        return;
    }

    /* 41 logical units through 265:1275 are 9 pixels again */
    colored = DrawAndCount(CLEARTYPE_QUALITY, -41, ScaleMapped);
    ok(colored != 0, "mapped text is gray\n");

    colored = DrawAndCount(CLEARTYPE_QUALITY, -41, ScaleMappedAdvanced);
    ok(colored != 0, "mapped text of the advanced mode is gray\n");

    colored = DrawAndCount(CLEARTYPE_QUALITY, -41, ScaleWorld);
    ok(colored != 0, "text under a world transform is gray\n");

    colored = DrawAndCount(ANTIALIASED_QUALITY, -41, ScaleMapped);
    ok(colored == 0, "antialiased text has %d colored pixels\n", colored);
}
