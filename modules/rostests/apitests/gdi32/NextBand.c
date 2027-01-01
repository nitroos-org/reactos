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

/* Outside a page: the whole page once, then nothing and an error */
static void
TestNoPage(HDC hdc, const char *label)
{
    RECT rc;
    INT query = NEXTBAND, ret;

    ret = Escape(hdc, QUERYESCSUPPORT, sizeof(query), (LPCSTR)&query, NULL);
    ok(ret == 1, "%s: QUERYESCSUPPORT(NEXTBAND) returned %d\n", label, ret);

    SetRect(&rc, -7, -7, -7, -7);
    ret = Escape(hdc, NEXTBAND, 0, NULL, &rc);
    ok(ret == 1, "%s: NEXTBAND returned %d, error %lu\n", label, ret, GetLastError());
    ok(rc.left == 0 && rc.top == 0 && rc.right == GetDeviceCaps(hdc, HORZRES) &&
       rc.bottom == GetDeviceCaps(hdc, VERTRES), "%s: band %s\n", label, wine_dbgstr_rect(&rc));

    SetRect(&rc, -7, -7, -7, -7);
    SetLastError(0xdeadbeef);
    ret = Escape(hdc, NEXTBAND, 0, NULL, &rc);
    ok(ret == SP_ERROR && GetLastError() == ERROR_INVALID_PARAMETER,
       "%s: second NEXTBAND returned %d, error %lu\n", label, ret, GetLastError());
    ok(rc.left == 0 && rc.top == 0 && rc.right == 0 && rc.bottom == 0, "%s: second band %s\n",
       label, wine_dbgstr_rect(&rc));
}

/* A DC that is not a printer's has no bands */
static void
TestNoPrinter(HDC hdc, const char *label)
{
    RECT rc;
    INT query = NEXTBAND, ret;

    SetLastError(0xdeadbeef);
    ret = Escape(hdc, QUERYESCSUPPORT, sizeof(query), (LPCSTR)&query, NULL);
    ok(ret == 0, "%s: QUERYESCSUPPORT(NEXTBAND) returned %d\n", label, ret);

    SetRect(&rc, -7, -7, -7, -7);
    ret = Escape(hdc, NEXTBAND, 0, NULL, &rc);
    ok(ret == 0, "%s: NEXTBAND returned %d\n", label, ret);
    ok(rc.left == -7 && rc.top == -7 && rc.right == -7 && rc.bottom == -7, "%s: rectangle %s\n",
       label, wine_dbgstr_rect(&rc));
    ok(GetLastError() == 0xdeadbeef, "%s: error %lu\n", label, GetLastError());
}

static void
TestDeviceContexts(PCWSTR printer)
{
    HDC hdc, ic, compatible, screen;

    screen = GetDC(NULL);
    TestNoPrinter(screen, "screen DC");
    ReleaseDC(NULL, screen);

    hdc = CreateDCW(L"WINSPOOL", printer, NULL, NULL);
    ic = CreateICW(L"WINSPOOL", printer, NULL, NULL);
    if (!hdc || !ic)
    {
        skip("No printer DC: %lu\n", GetLastError());
    }
    else
    {
        TestNoPage(hdc, "printer DC");
        TestNoPage(ic, "printer IC");
        compatible = CreateCompatibleDC(hdc);
        TestNoPrinter(compatible, "compatible DC");
        DeleteDC(compatible);
    }
    if (hdc)
        DeleteDC(hdc);
    if (ic)
        DeleteDC(ic);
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

    TestDeviceContexts(printer);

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
        TestNoPage(hdc, "between the pages");
        TestPage(hdc, 2);
        AbortDoc(hdc);
    }
    if (hdc)
        DeleteDC(hdc);
    DeleteFileW(output);
}
