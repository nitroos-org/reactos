/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests that DeviceCapabilities, DocumentProperties and the printer DC of the default printer agree
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <stdlib.h>
#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winuser.h>
#include <wingdi.h>
#include <winspool.h>

#define MAX_PAPERS 256

typedef BOOL (WINAPI *PFN_CONVERT)(PWSTR, PDEVMODEW, PDEVMODEW, PLONG, DWORD);

static WCHAR g_szPrinter[260];
static WORD g_wPapers[MAX_PAPERS];
static POINT g_ptSizes[MAX_PAPERS];
static WCHAR g_szNames[MAX_PAPERS][64];
static int g_cPapers;

static int
FindPaper(int iPaper)
{
    int i;

    for (i = 0; i < g_cPapers; i++)
    {
        if (g_wPapers[i] == iPaper)
            return i;
    }

    return -1;
}

static void
TestPapers(void)
{
    static CHAR szNamesA[MAX_PAPERS][64];
    CHAR szPrinterA[520], szName[128];
    PCWSTR pszP = g_szPrinter;
    DWORD c;
    int i;

    c = DeviceCapabilitiesW(pszP, NULL, DC_PAPERS, NULL, NULL);
    ok(c != (DWORD)-1 && c > 0 && c <= MAX_PAPERS, "DC_PAPERS returned %ld\n", c);
    if (c == (DWORD)-1 || c == 0 || c > MAX_PAPERS)
        return;
    g_cPapers = c;

    c = DeviceCapabilitiesW(pszP, NULL, DC_PAPERS, (PWSTR)g_wPapers, NULL);
    ok(c == (DWORD)g_cPapers, "DC_PAPERS filled %ld of %d\n", c, g_cPapers);
    c = DeviceCapabilitiesW(pszP, NULL, DC_PAPERSIZE, (PWSTR)g_ptSizes, NULL);
    ok(c == (DWORD)g_cPapers, "DC_PAPERSIZE returned %ld, expected %d\n", c, g_cPapers);
    c = DeviceCapabilitiesW(pszP, NULL, DC_PAPERNAMES, (PWSTR)g_szNames, NULL);
    ok(c == (DWORD)g_cPapers, "DC_PAPERNAMES returned %ld, expected %d\n", c, g_cPapers);

    WideCharToMultiByte(CP_ACP, 0, g_szPrinter, -1, szPrinterA, sizeof(szPrinterA), NULL, NULL);
    c = DeviceCapabilitiesA(szPrinterA, NULL, DC_PAPERNAMES, (PSTR)szNamesA, NULL);
    ok(c == (DWORD)g_cPapers, "ANSI DC_PAPERNAMES returned %ld, expected %d\n", c, g_cPapers);

    for (i = 0; i < g_cPapers; i++)
    {
        ok(g_ptSizes[i].x > 0 && g_ptSizes[i].y > 0, "Paper %u: size %ld x %ld\n",
           g_wPapers[i], g_ptSizes[i].x, g_ptSizes[i].y);
        ok(g_szNames[i][0] != 0, "Paper %u has no name\n", g_wPapers[i]);
        WideCharToMultiByte(CP_ACP, 0, g_szNames[i], 64, szName, sizeof(szName), NULL, NULL);
        ok(!strncmp(szNamesA[i], szName, 63), "Paper %u: ANSI name \"%.64s\", expected \"%.64s\"\n",
           g_wPapers[i], szNamesA[i], szName);
    }
}

static BOOL
GetDevMode(PDEVMODEW pdmIn, PDEVMODEW pdmOut)
{
    LONG lRet = DocumentPropertiesW(NULL, NULL, g_szPrinter, pdmOut, pdmIn,
                                    pdmIn ? DM_IN_BUFFER | DM_OUT_BUFFER : DM_OUT_BUFFER);
    ok(lRet == IDOK, "DocumentPropertiesW returned %ld, error %lu\n", lRet, GetLastError());
    return lRet == IDOK;
}

/* A DC created with the DEVMODE has the page the DEVMODE names */
static void
CheckDC(PDEVMODEW pdm)
{
    int i = FindPaper(pdm->dmPaperSize);
    LONG x, y, cx, cy;
    HDC hdc;

    if (i < 0)
        return;

    x = g_ptSizes[i].x;
    y = g_ptSizes[i].y;
    if (pdm->dmOrientation == DMORIENT_LANDSCAPE)
    {
        x = g_ptSizes[i].y;
        y = g_ptSizes[i].x;
    }

    hdc = CreateDCW(NULL, g_szPrinter, NULL, pdm);
    ok(hdc != NULL, "Paper %d, orientation %d: CreateDCW failed with %lu\n",
       pdm->dmPaperSize, pdm->dmOrientation, GetLastError());
    if (!hdc)
        return;

    /* PHYSICALWIDTH/HEIGHT are in pixels of the DC's resolution; allow a millimetre */
    cx = MulDiv(GetDeviceCaps(hdc, PHYSICALWIDTH), 254, GetDeviceCaps(hdc, LOGPIXELSX));
    cy = MulDiv(GetDeviceCaps(hdc, PHYSICALHEIGHT), 254, GetDeviceCaps(hdc, LOGPIXELSY));
    ok(labs(cx - x) <= 10 && labs(cy - y) <= 10, "Paper %d, orientation %d: page %ld x %ld, expected %ld x %ld\n",
       pdm->dmPaperSize, pdm->dmOrientation, cx, cy, x, y);
    DeleteDC(hdc);
}

static void
TestDevMode(void)
{
    PDEVMODEW pdm, pdmIn;
    LONG cb;
    int i;

    cb = DocumentPropertiesW(NULL, NULL, g_szPrinter, NULL, NULL, 0);
    ok(cb >= (LONG)FIELD_OFFSET(DEVMODEW, dmICMMethod), "DocumentPropertiesW size is %ld\n", cb);
    if (cb <= 0)
        return;

    pdm = calloc(1, cb);
    pdmIn = calloc(1, cb);
    if (!GetDevMode(NULL, pdm))
        goto Done;

    ok(pdm->dmSize + pdm->dmDriverExtra <= cb, "dmSize %u + dmDriverExtra %u exceeds %ld\n",
       pdm->dmSize, pdm->dmDriverExtra, cb);
    ok((DWORD)DeviceCapabilitiesW(g_szPrinter, NULL, DC_SIZE, NULL, NULL) == pdm->dmSize,
       "DC_SIZE and dmSize %u differ\n", pdm->dmSize);
    {
        char szPrinterA[2 * MAX_PATH];
        DWORD c;

        WideCharToMultiByte(CP_ACP, 0, g_szPrinter, -1, szPrinterA, sizeof(szPrinterA), NULL, NULL);
        c = DeviceCapabilitiesA(szPrinterA, NULL, DC_SIZE, NULL, NULL);
        ok(c == pdm->dmSize - (sizeof(DEVMODEW) - sizeof(DEVMODEA)), "ANSI DC_SIZE is %ld, dmSize %u\n",
           c, pdm->dmSize);
    }
    ok((pdm->dmFields & (DM_ORIENTATION | DM_PAPERSIZE)) == (DM_ORIENTATION | DM_PAPERSIZE),
       "dmFields is %#lx\n", pdm->dmFields);
    ok(!wcsncmp(pdm->dmDeviceName, g_szPrinter, CCHDEVICENAME - 1), "dmDeviceName is %S\n", pdm->dmDeviceName);
    ok(FindPaper(pdm->dmPaperSize) >= 0, "Paper %d is not listed\n", pdm->dmPaperSize);
    ok(DeviceCapabilitiesW(g_szPrinter, NULL, DC_ORIENTATION, NULL, NULL) != (DWORD)-1, "DC_ORIENTATION failed\n");
    ok((LONG)DeviceCapabilitiesW(g_szPrinter, NULL, DC_COPIES, NULL, NULL) >= 1, "DC_COPIES failed\n");

    for (i = 0; i < g_cPapers; i++)
    {
        memcpy(pdmIn, pdm, cb);
        pdmIn->dmPaperSize = g_wPapers[i];
        pdmIn->dmFields |= DM_PAPERSIZE;
        pdmIn->dmOrientation = (i & 1) ? DMORIENT_PORTRAIT : DMORIENT_LANDSCAPE;
        if (!GetDevMode(pdmIn, pdmIn))
            continue;

        ok(pdmIn->dmPaperSize == g_wPapers[i], "Paper is %d, asked for %u\n", pdmIn->dmPaperSize, g_wPapers[i]);
        ok(pdmIn->dmOrientation == ((i & 1) ? DMORIENT_PORTRAIT : DMORIENT_LANDSCAPE),
           "Paper %u: orientation is %d\n", g_wPapers[i], pdmIn->dmOrientation);
        CheckDC(pdmIn);
    }

    /* A paper size the driver does not have is not handed back */
    memcpy(pdmIn, pdm, cb);
    pdmIn->dmPaperSize = 0x7ff0;
    pdmIn->dmFields |= DM_PAPERSIZE;
    if (GetDevMode(pdmIn, pdmIn))
        ok(FindPaper(pdmIn->dmPaperSize) >= 0, "Unknown paper gave %d\n", pdmIn->dmPaperSize);

Done:
    free(pdm);
    free(pdmIn);
}

static void
TestConvertDevMode(void)
{
    PDRIVER_INFO_3W pdi;
    PFN_CONVERT pConvert;
    HANDLE hPrinter;
    HMODULE hModule;
    DEVMODEW *pdm;
    DWORD cbNeeded = 0;
    LONG cb = 0, cbDevMode;
    BOOL bRet;

    if (!OpenPrinterW(g_szPrinter, &hPrinter, NULL))
        return;
    GetPrinterDriverW(hPrinter, NULL, 3, NULL, 0, &cbNeeded);
    pdi = malloc(cbNeeded + 1);
    bRet = GetPrinterDriverW(hPrinter, NULL, 3, (PBYTE)pdi, cbNeeded, &cbNeeded);
    ok(bRet, "GetPrinterDriverW failed with %lu\n", GetLastError());
    ClosePrinter(hPrinter);

    if (bRet)
    {
        PCWSTR Files[3] = { pdi->pDriverPath, pdi->pDataFile, pdi->pConfigFile };
        int i;

        for (i = 0; i < 3; i++)
            ok(GetFileAttributesW(Files[i]) != INVALID_FILE_ATTRIBUTES, "%S is not there\n", Files[i]);
    }

    hModule = bRet ? LoadLibraryW(pdi->pConfigFile) : NULL;
    ok(hModule != NULL, "Cannot load the configuration file, error %lu\n", GetLastError());
    pConvert = hModule ? (PFN_CONVERT)GetProcAddress(hModule, "DrvConvertDevMode") : NULL;
    ok(pConvert != NULL, "No DrvConvertDevMode\n");
    if (pConvert)
    {
        cbDevMode = DocumentPropertiesW(NULL, NULL, g_szPrinter, NULL, NULL, 0);
        SetLastError(0xdeadbeef);
        /* 4 is CDM_DRIVER_DEFAULT */
        bRet = pConvert(g_szPrinter, NULL, NULL, &cb, 4);
        ok(!bRet && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "Size query returned %d, error %lu\n",
           bRet, GetLastError());
        ok(cb == cbDevMode, "Needed %ld, DocumentProperties needs %ld\n", cb, cbDevMode);
        if (cb > 0)
        {
            pdm = calloc(1, cb);
            bRet = pConvert(g_szPrinter, NULL, pdm, &cb, 4);
            ok(bRet, "Driver default failed with %lu\n", GetLastError());
            ok(FindPaper(pdm->dmPaperSize) >= 0, "Paper %d is not listed\n", pdm->dmPaperSize);
            free(pdm);
        }
    }

    if (hModule)
        FreeLibrary(hModule);
    free(pdi);
}

/*
 * The driver has no property pages: asking for its dialog must return. ReactOS
 * only, a driver with pages would wait for the user.
 */
static void
TestPrompt(void)
{
    HANDLE hPrinter;
    DEVMODEW *pdm;
    LONG cb, lRet;
    HWND hwnd;

    if (!is_reactos() || !OpenPrinterW(g_szPrinter, &hPrinter, NULL))
        return;

    hwnd = CreateWindowW(L"STATIC", L"owner", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, NULL, NULL);
    cb = DocumentPropertiesW(NULL, hPrinter, g_szPrinter, NULL, NULL, 0);
    pdm = calloc(1, cb > 0 ? cb : sizeof(*pdm));
    DocumentPropertiesW(NULL, hPrinter, g_szPrinter, pdm, NULL, DM_OUT_BUFFER);

    lRet = DocumentPropertiesW(hwnd, hPrinter, g_szPrinter, pdm, pdm, DM_IN_PROMPT | DM_IN_BUFFER | DM_OUT_BUFFER);
    ok(lRet != IDOK, "Prompt without pages returned %ld\n", lRet);
    ok(!PrinterProperties(hwnd, hPrinter), "PrinterProperties succeeded\n");

    free(pdm);
    DestroyWindow(hwnd);
    ClosePrinter(hPrinter);
}

START_TEST(DeviceCapabilities)
{
    DWORD cch = _countof(g_szPrinter);

    if (!GetDefaultPrinterW(g_szPrinter, &cch))
    {
        skip("No default printer\n");
        return;
    }

    TestPapers();
    if (!g_cPapers)
        return;
    TestDevMode();
    TestConvertDevMode();
    TestPrompt();
}
