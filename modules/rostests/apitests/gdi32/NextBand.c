/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the NEXTBAND escape on a printer DC
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/* The first call hands out a band of the page, the second says that there is none left */
static void
TestPage(HDC hdc, int nPage)
{
    RECT rc;
    INT ret;

    ok(StartPage(hdc) > 0, "page %d: StartPage failed: %lu\n", nPage, GetLastError());

    SetRect(&rc, -1, -1, -1, -1);
    ret = Escape(hdc, NEXTBAND, 0, NULL, &rc);
    ok(ret > 0, "page %d: NEXTBAND returned %d, error %lu\n", nPage, ret, GetLastError());
    ok(!IsRectEmpty(&rc) && rc.left >= 0 && rc.top >= 0 &&
       rc.right <= GetDeviceCaps(hdc, HORZRES) && rc.bottom <= GetDeviceCaps(hdc, VERTRES),
       "page %d: first band %s\n", nPage, wine_dbgstr_rect(&rc));
    TextOutW(hdc, 100, 100, L"band", 4);

    SetRect(&rc, -1, -1, -1, -1);
    ret = Escape(hdc, NEXTBAND, 0, NULL, &rc);
    ok(ret > 0, "page %d: second NEXTBAND returned %d, error %lu\n", nPage, ret, GetLastError());
    ok(IsRectEmpty(&rc), "page %d: second band %s\n", nPage, wine_dbgstr_rect(&rc));

    ok(EndPage(hdc) > 0, "page %d: EndPage failed: %lu\n", nPage, GetLastError());
}

START_TEST(NextBand)
{
    WCHAR directory[MAX_PATH], output[MAX_PATH], printer[256];
    DOCINFOW document = { sizeof(document), L"NEXTBAND", NULL, NULL, 0 };
    DWORD size;
    HDC hdc;

    size = GetEnvironmentVariableW(L"GDI_TEST_PRINTER", printer, ARRAYSIZE(printer));
    if (size == 0 || size >= ARRAYSIZE(printer))
        lstrcpyW(printer, L"Dummy Printer On LPT1");

    /* The job goes to a temporary file of its own */
    if (!GetTempPathW(ARRAYSIZE(directory), directory) ||
        !GetTempFileNameW(directory, L"nxb", 0, output))
    {
        skip("No temporary file name: %lu\n", GetLastError());
        return;
    }
    document.lpszOutput = output;

    hdc = CreateDCW(L"WINSPOOL", printer, NULL, NULL);
    if (!hdc || StartDocW(hdc, &document) <= 0)
    {
        skip("The printer does not take a document: %lu\n", GetLastError());
    }
    else
    {
        TestPage(hdc, 1);
        TestPage(hdc, 2);
        AbortDoc(hdc);
    }
    if (hdc)
        DeleteDC(hdc);
    DeleteFileW(output);
}
