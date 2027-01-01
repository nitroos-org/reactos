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

/* The number of pixels of the upper left corner that are not a shade of gray */
static int
CountColored(HDC source)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, CY, 1, 32, BI_RGB } };
    DWORD *bits;
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    int i, colored = 0, ink = 0;

    SelectObject(hdc, bitmap);
    if (!BitBlt(hdc, 0, 0, CX, CY, source, 0, 0, SRCCOPY))
        colored = -1;
    GdiFlush();

    for (i = 0; colored != -1 && i < CX * CY; i++)
    {
        BYTE b = bits[i] & 0xff, g = (bits[i] >> 8) & 0xff, r = (bits[i] >> 16) & 0xff;

        if (r != g || g != b)
            colored++;
        if (r < 255 || g < 255 || b < 255)
            ink++;
    }
    if (colored != -1)
        ok(ink != 0, "nothing was drawn\n");

    DeleteDC(hdc);
    DeleteObject(bitmap);
    return colored;
}

/* A scaled line on a page of a printer, printed to a file */
static void
TestPrinterPage(BOOL advanced)
{
    static const WCHAR text[] = L"1,234,567.50 Item 4,321,098.75";
    WCHAR directory[MAX_PATH], output[MAX_PATH];
    DOCINFOW document = { sizeof(document), L"Mapped ClearType", NULL, NULL, 0 };
    HDC printer;
    HFONT font, old_font;
    int colored;

    if (!GetTempPathW(ARRAYSIZE(directory), directory) ||
        !GetTempFileNameW(directory, L"mct", 0, output))
    {
        skip("No temporary file name: %lu\n", GetLastError());
        return;
    }
    document.lpszOutput = output;

    printer = CreateDCW(L"WINSPOOL", L"Dummy Printer On LPT1", NULL, NULL);
    if (!printer)
    {
        skip("No printer: %lu\n", GetLastError());
        DeleteFileW(output);
        return;
    }
    if (StartDocW(printer, &document) <= 0 || StartPage(printer) <= 0)
    {
        skip("Cannot print: %lu\n", GetLastError());
        DeleteDC(printer);
        DeleteFileW(output);
        return;
    }

    font = CreateFontW(-41, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                       FF_SWISS | VARIABLE_PITCH, L"Tahoma");
    SaveDC(printer);
    if (advanced)
        SetGraphicsMode(printer, GM_ADVANCED);
    SetMapMode(printer, MM_ANISOTROPIC);
    SetWindowExtEx(printer, 1275, 1650, NULL);
    SetViewportExtEx(printer, 265, 343, NULL);
    old_font = SelectObject(printer, font);
    SetBkMode(printer, TRANSPARENT);
    ok(TextOutW(printer, 71, 73, text, lstrlenW(text)), "TextOutW failed: %lu\n", GetLastError());
    SelectObject(printer, old_font);
    RestoreDC(printer, -1);

    /* Windows does not let a program read a printer page back */
    colored = CountColored(printer);
    if (colored == -1)
        skip("The page cannot be read\n");
    else
        ok(colored == 0, "printer page (advanced %d) has %d colored pixels\n", advanced, colored);

    AbortDoc(printer);
    DeleteDC(printer);
    DeleteObject(font);
    DeleteFileW(output);
}

/* Turned and mirrored text is gray */
static void
TestTurnedText(const char *name, const XFORM *xform, int escapement, int x, int y)
{
    static const WCHAR text[] = L"1,234,567.50 Item 4,321,098.75";
    HDC hdc = CreateCompatibleDC(NULL);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), CX, CY, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP bitmap = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HFONT font = CreateFontW(xform ? -41 : -9, 0, escapement, escapement, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FF_SWISS | VARIABLE_PITCH, L"Tahoma");
    int colored;

    SelectObject(hdc, bitmap);
    PatBlt(hdc, 0, 0, CX, CY, WHITENESS);
    if (xform)
    {
        SetGraphicsMode(hdc, GM_ADVANCED);
        ok(SetWorldTransform(hdc, xform), "SetWorldTransform failed: %lu\n", GetLastError());
    }
    SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    ok(TextOutW(hdc, x, y, text, lstrlenW(text)), "TextOutW failed: %lu\n", GetLastError());
    ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);

    colored = CountColored(hdc);
    ok(colored == 0, "%s text has %d colored pixels\n", name, colored);

    DeleteDC(hdc);
    DeleteObject(bitmap);
    DeleteObject(font);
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

    {
        /* 265:1275 as above, turned by 10 degrees or mirrored from left to right */
        XFORM turned = { 0.2047f, 0.0361f, -0.0361f, 0.2047f, 15, 15 };
        XFORM mirrored = { -265.0f / 1275, 0, 0, 265.0f / 1275, 250, 15 };

        TestTurnedText("turned", &turned, 0, 0, 0);
        TestTurnedText("mirrored", &mirrored, 0, 0, 0);
        TestTurnedText("escapement", NULL, 100, 15, 60);
    }

    TestPrinterPage(FALSE);
    TestPrinterPage(TRUE);
}
