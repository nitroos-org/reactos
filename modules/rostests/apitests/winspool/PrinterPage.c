/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests that the page escapes and a metafile DC describe the page of the default printer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

static const struct
{
    int nIndex;
    PCSTR pszName;
} g_Caps[] =
{
    { HORZSIZE, "HORZSIZE" },
    { VERTSIZE, "VERTSIZE" },
    { HORZRES, "HORZRES" },
    { VERTRES, "VERTRES" },
    { LOGPIXELSX, "LOGPIXELSX" },
    { LOGPIXELSY, "LOGPIXELSY" },
    { PHYSICALWIDTH, "PHYSICALWIDTH" },
    { PHYSICALHEIGHT, "PHYSICALHEIGHT" },
    { PHYSICALOFFSETX, "PHYSICALOFFSETX" },
    { PHYSICALOFFSETY, "PHYSICALOFFSETY" },
};

static void
TestEscapes(HDC hdc)
{
    POINT pt;
    int ret;

    pt.x = pt.y = -12345;
    ret = Escape(hdc, GETPHYSPAGESIZE, 0, NULL, &pt);
    ok(ret > 0, "GETPHYSPAGESIZE returned %d\n", ret);
    ok_int(pt.x, GetDeviceCaps(hdc, PHYSICALWIDTH));
    ok_int(pt.y, GetDeviceCaps(hdc, PHYSICALHEIGHT));

    pt.x = pt.y = -12345;
    ret = Escape(hdc, GETPRINTINGOFFSET, 0, NULL, &pt);
    ok(ret > 0, "GETPRINTINGOFFSET returned %d\n", ret);
    ok_int(pt.x, GetDeviceCaps(hdc, PHYSICALOFFSETX));
    ok_int(pt.y, GetDeviceCaps(hdc, PHYSICALOFFSETY));
}

/* A metafile DC and the header of its metafile describe the device hdcDevice; hdcRef is what the DC is made from */
static void
TestMetafile(PCSTR pszWhat, HDC hdcRef, HDC hdcDevice)
{
    ENHMETAHEADER emh;
    HENHMETAFILE hemf;
    HDC hdc;
    POINT pt;
    int i, iExpected, iValue;

    hdc = CreateEnhMetaFileW(hdcRef, NULL, NULL, NULL);
    ok(hdc != NULL, "%s: CreateEnhMetaFileW failed with %lu\n", pszWhat, GetLastError());
    if (!hdc)
        return;

    for (i = 0; i < _countof(g_Caps); i++)
    {
        iExpected = GetDeviceCaps(hdcDevice, g_Caps[i].nIndex);
        iValue = GetDeviceCaps(hdc, g_Caps[i].nIndex);
        ok(iValue == iExpected, "%s: %s is %d, expected %d\n", pszWhat, g_Caps[i].pszName, iValue, iExpected);
    }

    /* 100 mm */
    SetMapMode(hdc, MM_LOMETRIC);
    pt.x = 1000;
    pt.y = -1000;
    LPtoDP(hdc, &pt, 1);
    iExpected = MulDiv(100, GetDeviceCaps(hdcDevice, HORZRES), GetDeviceCaps(hdcDevice, HORZSIZE));
    ok(abs(pt.x - iExpected) <= 1, "%s: 100 mm are %ld pixels, expected %d\n", pszWhat, pt.x, iExpected);
    iExpected = MulDiv(100, GetDeviceCaps(hdcDevice, VERTRES), GetDeviceCaps(hdcDevice, VERTSIZE));
    ok(abs(pt.y - iExpected) <= 1, "%s: 100 mm are %ld lines, expected %d\n", pszWhat, pt.y, iExpected);

    hemf = CloseEnhMetaFile(hdc);
    ok(hemf != NULL, "%s: CloseEnhMetaFile failed with %lu\n", pszWhat, GetLastError());
    if (!hemf)
        return;

    ZeroMemory(&emh, sizeof(emh));
    ok(GetEnhMetaFileHeader(hemf, sizeof(emh), &emh) != 0, "%s: no header\n", pszWhat);
    ok_int(emh.szlDevice.cx, GetDeviceCaps(hdcDevice, HORZRES));
    ok_int(emh.szlDevice.cy, GetDeviceCaps(hdcDevice, VERTRES));
    ok_int(emh.szlMillimeters.cx, GetDeviceCaps(hdcDevice, HORZSIZE));
    ok_int(emh.szlMillimeters.cy, GetDeviceCaps(hdcDevice, VERTSIZE));
    DeleteEnhMetaFile(hemf);
}

START_TEST(PrinterPage)
{
    WCHAR szPrinter[260];
    DWORD cch = _countof(szPrinter);
    HDC hdc, hdcScreen;

    hdcScreen = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    ok(hdcScreen != NULL, "No screen IC\n");
    TestMetafile("No reference", NULL, hdcScreen);
    TestMetafile("Screen", hdcScreen, hdcScreen);
    DeleteDC(hdcScreen);

    if (!GetDefaultPrinterW(szPrinter, &cch))
    {
        skip("No default printer\n");
        return;
    }

    hdc = CreateICW(NULL, szPrinter, NULL, NULL);
    ok(hdc != NULL, "CreateICW failed with %lu\n", GetLastError());
    if (hdc)
    {
        TestEscapes(hdc);
        TestMetafile("Printer IC", hdc, hdc);
        DeleteDC(hdc);
    }

    hdc = CreateDCW(NULL, szPrinter, NULL, NULL);
    ok(hdc != NULL, "CreateDCW failed with %lu\n", GetLastError());
    if (hdc)
    {
        TestEscapes(hdc);
        TestMetafile("Printer DC", hdc, hdc);
        DeleteDC(hdc);
    }
}
