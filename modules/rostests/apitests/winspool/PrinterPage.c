/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests that the page escapes and a metafile DC describe the page of the default printer
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdarg.h>
#include <stdlib.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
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

static const struct
{
    int nEscape;
    PCSTR pszName;
    int nIndexX;
    int nIndexY;
} g_Escapes[] =
{
    { GETPHYSPAGESIZE, "GETPHYSPAGESIZE", PHYSICALWIDTH, PHYSICALHEIGHT },
    { GETPRINTINGOFFSET, "GETPRINTINGOFFSET", PHYSICALOFFSETX, PHYSICALOFFSETY },
};

/* hdcPage is the printer DC whose page the escapes tell, or NULL if hdc has none */
static void
TestEscapes(PCSTR pszWhat, HDC hdc, HDC hdcPage)
{
    POINT pt;
    int i, ret;

    for (i = 0; i < _countof(g_Escapes); i++)
    {
        PCSTR pszName = g_Escapes[i].pszName;

        ret = Escape(hdc, QUERYESCSUPPORT, sizeof(g_Escapes[i].nEscape), (LPCSTR)&g_Escapes[i].nEscape, NULL);
        if (hdcPage)
            ok(ret == 1, "%s: the query for %s returned %d\n", pszWhat, pszName, ret);
        else
            ok(ret <= 0, "%s: the query for %s returned %d\n", pszWhat, pszName, ret);
        ret = ExtEscape(hdc, QUERYESCSUPPORT, sizeof(g_Escapes[i].nEscape), (LPCSTR)&g_Escapes[i].nEscape, 0, NULL);
        ok(ret == 0, "%s: the ExtEscape query for %s returned %d\n", pszWhat, pszName, ret);

        pt.x = pt.y = -12345;
        ret = Escape(hdc, g_Escapes[i].nEscape, 0, NULL, &pt);
        if (hdcPage)
        {
            ok(ret == 1, "%s: %s returned %d\n", pszWhat, pszName, ret);
            ok(pt.x == GetDeviceCaps(hdcPage, g_Escapes[i].nIndexX) && pt.y == GetDeviceCaps(hdcPage, g_Escapes[i].nIndexY),
               "%s: %s gave %ld,%ld\n", pszWhat, pszName, pt.x, pt.y);
        }
        else
        {
            ok(ret <= 0, "%s: %s returned %d\n", pszWhat, pszName, ret);
            ok(pt.x == -12345 && pt.y == -12345, "%s: %s gave %ld,%ld\n", pszWhat, pszName, pt.x, pt.y);
        }
    }
}

/* A metafile DC and the header of its metafile describe the device hdcDevice; hdcRef is what the DC is made from */
static void
TestMetafile(PCSTR pszWhat, HDC hdcRef, HDC hdcDevice, BOOL bPrinter)
{
    ENHMETAHEADER emh;
    HENHMETAFILE hemf;
    HDC hdc;
    POINT pt;
    RECT rc;
    int i, iExpected, iValue, cx, cy;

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

    /* All of the device is visible, and nothing behind it */
    cx = GetDeviceCaps(hdcDevice, HORZRES);
    cy = GetDeviceCaps(hdcDevice, VERTRES);
    rc.left = rc.top = rc.right = rc.bottom = -1;
    iValue = GetClipBox(hdc, &rc);
    ok(iValue == SIMPLEREGION, "%s: GetClipBox returned %d\n", pszWhat, iValue);
    ok(rc.left == 0 && rc.top == 0 && rc.right == cx && rc.bottom == cy,
       "%s: clip box %ld,%ld,%ld,%ld, expected 0,0,%d,%d\n", pszWhat, rc.left, rc.top, rc.right, rc.bottom, cx, cy);
    rc.left = 10;
    rc.right = 20;
    rc.top = cy - 20;
    rc.bottom = cy - 10;
    ok(RectVisible(hdc, &rc), "%s: the last lines are not visible\n", pszWhat);
    ok(PtVisible(hdc, cx - 1, cy - 1), "%s: the last pixel is not visible\n", pszWhat);
    rc.top = cy;
    rc.bottom = cy + 10;
    ok(!RectVisible(hdc, &rc), "%s: lines behind the last one are visible\n", pszWhat);

    if (bPrinter)
        TestEscapes(pszWhat, hdc, hdcDevice);

    /* 100 mm. HORZSIZE and VERTSIZE are whole millimetres, the scale may come from the exact size of the page */
    SetMapMode(hdc, MM_LOMETRIC);
    pt.x = 1000;
    pt.y = -1000;
    LPtoDP(hdc, &pt, 1);
    iExpected = MulDiv(100, GetDeviceCaps(hdcDevice, HORZRES), GetDeviceCaps(hdcDevice, HORZSIZE));
    ok(abs(pt.x - iExpected) <= 1 + iExpected / 100, "%s: 100 mm are %ld pixels, expected %d\n", pszWhat, pt.x, iExpected);
    iExpected = MulDiv(100, GetDeviceCaps(hdcDevice, VERTRES), GetDeviceCaps(hdcDevice, VERTSIZE));
    ok(abs(pt.y - iExpected) <= 1 + iExpected / 100, "%s: 100 mm are %ld lines, expected %d\n", pszWhat, pt.y, iExpected);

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

/*
 * The two escapes on a metafile DC of the screen. Windows takes them there and
 * tells an empty page, ReactOS does not know them on such a DC.
 */
static void
TestEscapesOfScreenMetafile(HDC hdcScreen)
{
    HDC hdc;
    POINT pt;
    int i, ret;

    hdc = CreateEnhMetaFileW(hdcScreen, NULL, NULL, NULL);
    ok(hdc != NULL, "CreateEnhMetaFileW failed with %lu\n", GetLastError());
    if (!hdc)
        return;

    for (i = 0; i < _countof(g_Escapes); i++)
    {
        PCSTR pszName = g_Escapes[i].pszName;

        ret = Escape(hdc, QUERYESCSUPPORT, sizeof(g_Escapes[i].nEscape), (LPCSTR)&g_Escapes[i].nEscape, NULL);
        ok(ret == 1 || ret == SP_ERROR, "The query for %s returned %d\n", pszName, ret);
        todo_if(is_reactos())
            ok(ret == 1, "The query for %s returned %d\n", pszName, ret);

        pt.x = pt.y = -12345;
        ret = Escape(hdc, g_Escapes[i].nEscape, 0, NULL, &pt);
        if (ret == SP_ERROR)
            ok(pt.x == -12345 && pt.y == -12345, "%s gave %ld,%ld\n", pszName, pt.x, pt.y);
        else
            ok(pt.x == 0 && pt.y == 0, "%s gave %ld,%ld\n", pszName, pt.x, pt.y);
        ok(ret == 1 || ret == SP_ERROR, "%s returned %d\n", pszName, ret);
        todo_if(is_reactos())
            ok(ret == 1, "%s returned %d\n", pszName, ret);
    }

    DeleteEnhMetaFile(CloseEnhMetaFile(hdc));
}

/* A logical inch of the metric and inch mapping modes is the inch of the page, not of the screen */
static void
TestMapModes(PCSTR pszWhat, HDC hdc)
{
    static const struct
    {
        int nMode;
        PCSTR pszName;
        int nInch; /* logical units in ten inches */
    } Modes[] =
    {
        { MM_LOMETRIC, "MM_LOMETRIC", 2540 },
        { MM_HIMETRIC, "MM_HIMETRIC", 25400 },
        { MM_LOENGLISH, "MM_LOENGLISH", 1000 },
        { MM_HIENGLISH, "MM_HIENGLISH", 10000 },
        { MM_TWIPS, "MM_TWIPS", 14400 },
    };
    int nDpiX = GetDeviceCaps(hdc, LOGPIXELSX);
    int nDpiY = GetDeviceCaps(hdc, LOGPIXELSY);
    int i, nSaved;

    for (i = 0; i < _countof(Modes); i++)
    {
        POINT pt = { Modes[i].nInch, -Modes[i].nInch };

        nSaved = SaveDC(hdc);
        ok(SetMapMode(hdc, Modes[i].nMode) == MM_TEXT, "%s: %s: SetMapMode failed\n", pszWhat, Modes[i].pszName);
        ok(LPtoDP(hdc, &pt, 1), "%s: %s: LPtoDP failed\n", pszWhat, Modes[i].pszName);
        /* The page is rounded to whole millimetres */
        ok(abs(pt.x - 10 * nDpiX) <= nDpiX / 20 && abs(pt.y - 10 * nDpiY) <= nDpiY / 20,
           "%s: %s: ten inches are %ld x %ld pixels, at %d x %d dpi\n",
           pszWhat, Modes[i].pszName, pt.x, pt.y, nDpiX, nDpiY);
        RestoreDC(hdc, nSaved);
    }
}

/* After ResetDC the modes measure the new page, as those of a new DC with that DEVMODE do */
static void
TestResetMapModes(PCSTR pszWhat, PWSTR pszPrinter, const DEVMODEW *pdm, DEVMODEW *pdmNew, BOOL bInfo)
{
    HDC hdc, hdcNew;
    SIZE Window, Viewport, WindowNew, ViewportNew;

    hdc = bInfo ? CreateICW(NULL, pszPrinter, NULL, pdm) : CreateDCW(NULL, pszPrinter, NULL, pdm);
    hdcNew = bInfo ? CreateICW(NULL, pszPrinter, NULL, pdmNew) : CreateDCW(NULL, pszPrinter, NULL, pdmNew);
    ok(hdc != NULL && hdcNew != NULL, "%s: no DC, error %lu\n", pszWhat, GetLastError());
    if (hdc && hdcNew)
    {
        ok(ResetDCW(hdc, pdmNew) == hdc, "%s: ResetDCW failed with %lu\n", pszWhat, GetLastError());
        TestMapModes(pszWhat, hdc);

        SetMapMode(hdc, MM_LOENGLISH);
        SetMapMode(hdcNew, MM_LOENGLISH);
        GetWindowExtEx(hdc, &Window);
        GetViewportExtEx(hdc, &Viewport);
        GetWindowExtEx(hdcNew, &WindowNew);
        GetViewportExtEx(hdcNew, &ViewportNew);
        ok(Window.cx == WindowNew.cx && Window.cy == WindowNew.cy,
           "%s: window %ld x %ld, a new DC has %ld x %ld\n",
           pszWhat, Window.cx, Window.cy, WindowNew.cx, WindowNew.cy);
        ok(Viewport.cx == ViewportNew.cx && Viewport.cy == ViewportNew.cy,
           "%s: viewport %ld x %ld, a new DC has %ld x %ld\n",
           pszWhat, Viewport.cx, Viewport.cy, ViewportNew.cx, ViewportNew.cy);
    }
    if (hdc)
        DeleteDC(hdc);
    if (hdcNew)
        DeleteDC(hdcNew);
}

static void
TestReset(PWSTR pszPrinter)
{
    HANDLE hPrinter;
    PDEVMODEW pdm = NULL, pdmNew = NULL;
    LONG cb;

    if (!OpenPrinterW(pszPrinter, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with %lu\n", GetLastError());
        return;
    }
    cb = DocumentPropertiesW(NULL, hPrinter, pszPrinter, NULL, NULL, 0);
    if (cb > 0)
    {
        pdm = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb);
        pdmNew = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb);
    }
    if (pdm && pdmNew && DocumentPropertiesW(NULL, hPrinter, pszPrinter, pdm, NULL, DM_OUT_BUFFER) == IDOK)
    {
        pdm->dmFields |= DM_ORIENTATION | DM_PRINTQUALITY | DM_YRESOLUTION;
        pdm->dmOrientation = DMORIENT_PORTRAIT;
        pdm->dmPrintQuality = pdm->dmYResolution = 150;

        CopyMemory(pdmNew, pdm, cb);
        pdmNew->dmPrintQuality = pdmNew->dmYResolution = 300;
        TestResetMapModes("DC reset to 300 dpi", pszPrinter, pdm, pdmNew, FALSE);
        TestResetMapModes("IC reset to 300 dpi", pszPrinter, pdm, pdmNew, TRUE);

        CopyMemory(pdmNew, pdm, cb);
        pdmNew->dmOrientation = DMORIENT_LANDSCAPE;
        TestResetMapModes("DC reset to landscape", pszPrinter, pdm, pdmNew, FALSE);
        TestResetMapModes("IC reset to landscape", pszPrinter, pdm, pdmNew, TRUE);
    }
    else
    {
        ok(FALSE, "No DEVMODE of the printer, size %ld\n", cb);
    }
    HeapFree(GetProcessHeap(), 0, pdm);
    HeapFree(GetProcessHeap(), 0, pdmNew);
    ClosePrinter(hPrinter);
}

/* A Letter page is 215.9 mm x 279.4 mm, HORZSIZE and VERTSIZE are the nearest whole numbers */
static void
TestLetterSize(PWSTR pszPrinter)
{
    PDEVMODEW pdm = NULL;
    HANDLE hPrinter;
    LONG cb;
    HDC hdc;

    if (!OpenPrinterW(pszPrinter, &hPrinter, NULL))
    {
        ok(FALSE, "OpenPrinterW failed with %lu\n", GetLastError());
        return;
    }
    cb = DocumentPropertiesW(NULL, hPrinter, pszPrinter, NULL, NULL, 0);
    if (cb > 0)
        pdm = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb);
    if (!pdm || DocumentPropertiesW(NULL, hPrinter, pszPrinter, pdm, NULL, DM_OUT_BUFFER) != IDOK)
    {
        ok(FALSE, "No DEVMODE of the printer, size %ld\n", cb);
        HeapFree(GetProcessHeap(), 0, pdm);
        ClosePrinter(hPrinter);
        return;
    }
    ClosePrinter(hPrinter);

    pdm->dmFields &= ~(DM_PAPERWIDTH | DM_PAPERLENGTH);
    pdm->dmFields |= DM_PAPERSIZE | DM_ORIENTATION;
    pdm->dmPaperSize = DMPAPER_LETTER;
    pdm->dmOrientation = DMORIENT_PORTRAIT;
    hdc = CreateICW(NULL, pszPrinter, NULL, pdm);
    ok(hdc != NULL, "CreateICW failed with %lu\n", GetLastError());
    HeapFree(GetProcessHeap(), 0, pdm);
    if (!hdc)
        return;

    /* With margins the two are the size of what can be printed */
    if (GetDeviceCaps(hdc, HORZRES) == GetDeviceCaps(hdc, PHYSICALWIDTH) &&
        GetDeviceCaps(hdc, VERTRES) == GetDeviceCaps(hdc, PHYSICALHEIGHT))
    {
        ok_int(GetDeviceCaps(hdc, HORZSIZE), 216);
        ok_int(GetDeviceCaps(hdc, VERTSIZE), 279);
    }
    else
    {
        skip("The printer has margins\n");
    }
    DeleteDC(hdc);
}

START_TEST(PrinterPage)
{
    WCHAR szPrinter[260];
    DWORD cch = _countof(szPrinter);
    HDC hdc, hdcScreen, hdcMem;
    HANDLE hPrinter = NULL;

    hdcScreen = CreateICW(L"DISPLAY", NULL, NULL, NULL);
    ok(hdcScreen != NULL, "No screen IC\n");
    TestEscapes("Screen", hdcScreen, NULL);
    TestMetafile("Metafile without a reference", NULL, hdcScreen, FALSE);
    TestMetafile("Metafile of the screen", hdcScreen, hdcScreen, FALSE);
    TestEscapesOfScreenMetafile(hdcScreen);
    hdcMem = CreateCompatibleDC(hdcScreen);
    TestMetafile("Metafile of a memory DC", hdcMem, hdcScreen, FALSE);
    DeleteDC(hdcMem);
    DeleteDC(hdcScreen);

    if (!GetDefaultPrinterW(szPrinter, &cch))
    {
        skip("No default printer\n");
        return;
    }

    if (!OpenPrinterW(szPrinter, &hPrinter, NULL) && GetLastError() == RPC_S_SERVER_UNAVAILABLE)
    {
        skip("The spooler does not run\n");
        return;
    }
    if (hPrinter)
        ClosePrinter(hPrinter);

    TestLetterSize(szPrinter);
    TestReset(szPrinter);

    hdc = CreateICW(NULL, szPrinter, NULL, NULL);
    ok(hdc != NULL, "CreateICW failed with %lu\n", GetLastError());
    if (hdc)
    {
        TestEscapes("Printer IC", hdc, hdc);
        TestMapModes("Printer IC", hdc);
        TestMetafile("Metafile of a printer IC", hdc, hdc, TRUE);
        DeleteDC(hdc);
    }

    hdc = CreateDCW(NULL, szPrinter, NULL, NULL);
    ok(hdc != NULL, "CreateDCW failed with %lu\n", GetLastError());
    if (hdc)
    {
        TestEscapes("Printer DC", hdc, hdc);
        TestMapModes("Printer DC", hdc);
        TestMetafile("Metafile of a printer DC", hdc, hdc, TRUE);
        DeleteDC(hdc);
    }
}
