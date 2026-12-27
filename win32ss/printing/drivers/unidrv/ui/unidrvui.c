/*
 * PROJECT:     ReactOS Printer Driver
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Configuration library of the raster page driver
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Printing renders each page into a bitmap in gdi32 (objects/printdrv.c), so no
 * graphics driver is loaded. The answers given here describe what that page path
 * does: the paper sizes it knows, a custom paper size, both orientations, one
 * copy per page and its resolution.
 */

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <winspool.h>
#include <winddiui.h>

#ifndef CDM_CONVERT
#define CDM_CONVERT         0x01
#define CDM_CONVERT351      0x02
#define CDM_DRIVER_DEFAULT  0x04
#endif

#define DRIVER_VERSION      0x0100
#define PAPER_NAME_LENGTH   64

/*
 * Resolution of a page unless the DEVMODE asks for another, and its limits.
 * gdi32 refuses a page bitmap over 96 MB: with these limits and MAX_PAPER every
 * page fits.
 */
#define DEFAULT_DPI         150
#define MIN_DPI             72
#define MAX_DPI             300

/* Longest side of a custom paper size, in tenths of a millimetre (the Tabloid length) */
#define MAX_PAPER           4318

#define DRIVER_FIELDS (DM_ORIENTATION | DM_PAPERSIZE | DM_PAPERLENGTH | DM_PAPERWIDTH | \
                       DM_COPIES | DM_PRINTQUALITY | DM_YRESOLUTION | DM_FORMNAME)

/* The paper sizes PrnDcPaperSize in gdi32 knows, in tenths of a millimetre */
static const struct
{
    WORD wPaper;
    LONG lWidth;
    LONG lLength;
    PCWSTR pwszName;
}
Papers[] =
{
    { DMPAPER_LETTER,    2159, 2794, L"Letter" },
    { DMPAPER_TABLOID,   2794, 4318, L"Tabloid" },
    { DMPAPER_LEGAL,     2159, 3556, L"Legal" },
    { DMPAPER_EXECUTIVE, 1842, 2667, L"Executive" },
    { DMPAPER_A3,        2970, 4200, L"A3" },
    { DMPAPER_A4,        2100, 2970, L"A4" },
    { DMPAPER_A5,        1480, 2100, L"A5" },
    { DMPAPER_B5,        1820, 2570, L"B5 (JIS)" }
};

static int
FindPaper(int iPaper)
{
    int i;

    for (i = 0; i < (int)ARRAYSIZE(Papers); i++)
    {
        if (Papers[i].wPaper == iPaper)
            return i;
    }

    return -1;
}

/* Copy at most cch - 1 characters and always terminate */
static void
CopyName(PWSTR pwszTarget, PCWSTR pwszSource, SIZE_T cch)
{
    SIZE_T i;

    for (i = 0; i + 1 < cch && pwszSource[i]; i++)
        pwszTarget[i] = pwszSource[i];

    pwszTarget[i] = 0;
}

static void
SetPaper(PDEVMODEW pdm, int i)
{
    pdm->dmFields &= ~(DM_PAPERWIDTH | DM_PAPERLENGTH);
    pdm->dmFields |= DM_PAPERSIZE | DM_FORMNAME;
    pdm->dmPaperSize = Papers[i].wPaper;
    pdm->dmPaperWidth = 0;
    pdm->dmPaperLength = 0;
    CopyName(pdm->dmFormName, Papers[i].pwszName, ARRAYSIZE(pdm->dmFormName));
}

/* Take over the settings of pdmIn that the page path honours; pdm is complete before and after */
static void
MergeDevMode(PDEVMODEW pdm, const DEVMODEW *pdmIn)
{
    DWORD dwFields;
    BOOL bCustom;
    int i = -1;

    if (!pdmIn || pdmIn->dmSize < FIELD_OFFSET(DEVMODEW, dmTTOption))
        return;

    dwFields = pdmIn->dmFields;

    if ((dwFields & DM_ORIENTATION) &&
        (pdmIn->dmOrientation == DMORIENT_PORTRAIT || pdmIn->dmOrientation == DMORIENT_LANDSCAPE))
    {
        pdm->dmOrientation = pdmIn->dmOrientation;
    }

    if (dwFields & DM_PAPERSIZE)
        i = FindPaper(pdmIn->dmPaperSize);

    /* A width and a length name a paper of their own when no other size is asked for */
    bCustom = (dwFields & DM_PAPERWIDTH) && (dwFields & DM_PAPERLENGTH) &&
              pdmIn->dmPaperWidth > 0 && pdmIn->dmPaperWidth <= MAX_PAPER &&
              pdmIn->dmPaperLength > 0 && pdmIn->dmPaperLength <= MAX_PAPER &&
              (!(dwFields & DM_PAPERSIZE) || pdmIn->dmPaperSize == 0 || pdmIn->dmPaperSize == DMPAPER_USER);

    if (i >= 0)
    {
        SetPaper(pdm, i);
    }
    else if (bCustom)
    {
        pdm->dmFields &= ~DM_FORMNAME;
        pdm->dmFields |= DM_PAPERSIZE | DM_PAPERWIDTH | DM_PAPERLENGTH;
        pdm->dmPaperSize = DMPAPER_USER;
        pdm->dmPaperWidth = pdmIn->dmPaperWidth;
        pdm->dmPaperLength = pdmIn->dmPaperLength;
        pdm->dmFormName[0] = 0;
    }

    /* A negative print quality is a DMRES_ constant: keep the resolution */
    if ((dwFields & DM_PRINTQUALITY) && pdmIn->dmPrintQuality > 0)
    {
        pdm->dmPrintQuality = min(max(pdmIn->dmPrintQuality, MIN_DPI), MAX_DPI);
        pdm->dmYResolution = pdm->dmPrintQuality;
    }
    if ((dwFields & DM_YRESOLUTION) && pdmIn->dmYResolution > 0)
        pdm->dmYResolution = min(max(pdmIn->dmYResolution, MIN_DPI), MAX_DPI);
}

/* The DEVMODE of the driver, before any setting of the printer or of a caller */
static void
InitDevMode(PDEVMODEW pdm, PCWSTR pwszPrinterName)
{
    DWORD dwPaper = 0;
    int i = -1;

    ZeroMemory(pdm, sizeof(*pdm));
    if (pwszPrinterName)
        CopyName(pdm->dmDeviceName, pwszPrinterName, ARRAYSIZE(pdm->dmDeviceName));

    pdm->dmSpecVersion = DM_SPECVERSION;
    pdm->dmDriverVersion = DRIVER_VERSION;
    pdm->dmSize = sizeof(*pdm);
    pdm->dmFields = DM_ORIENTATION | DM_COPIES | DM_PRINTQUALITY | DM_YRESOLUTION;
    pdm->dmOrientation = DMORIENT_PORTRAIT;
    pdm->dmCopies = 1;
    pdm->dmPrintQuality = DEFAULT_DPI;
    pdm->dmYResolution = DEFAULT_DPI;

    /* The paper size of the user's locale is a DMPAPER_ value */
    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_IPAPERSIZE | LOCALE_RETURN_NUMBER,
                       (PWSTR)&dwPaper, sizeof(dwPaper) / sizeof(WCHAR)))
    {
        i = FindPaper(dwPaper);
    }

    SetPaper(pdm, i >= 0 ? i : 0);
}

/*
 * The DEVMODE of a printer: the driver's, with the printer's own settings on
 * top. pwszName may be NULL: the printer then gives its name.
 */
static BOOL
GetDefaultDevMode(HANDLE hPrinter, PCWSTR pwszName, PDEVMODEW pdm)
{
    PPRINTER_INFO_2W ppi2 = NULL;
    DWORD cbNeeded = 0;

    if (hPrinter)
    {
        GetPrinterW(hPrinter, 2, NULL, 0, &cbNeeded);
        if (cbNeeded)
            ppi2 = HeapAlloc(GetProcessHeap(), 0, cbNeeded);

        if (ppi2 && !GetPrinterW(hPrinter, 2, (PBYTE)ppi2, cbNeeded, &cbNeeded))
        {
            HeapFree(GetProcessHeap(), 0, ppi2);
            ppi2 = NULL;
        }
    }

    InitDevMode(pdm, ppi2 && ppi2->pPrinterName ? ppi2->pPrinterName : pwszName);

    if (ppi2)
    {
        MergeDevMode(pdm, ppi2->pDevMode);
        HeapFree(GetProcessHeap(), 0, ppi2);
    }

    return TRUE;
}

DWORD WINAPI
DrvDeviceCapabilities(HANDLE hPrinter, PWSTR pDeviceName, WORD iDevCap, PVOID pvOutput, PDEVMODE pDevMode)
{
    PWORD pwOutput = pvOutput;
    PPOINT pptOutput = pvOutput;
    PLONG plOutput = pvOutput;
    PWSTR pwszOutput = pvOutput;
    DWORD i;

    UNREFERENCED_PARAMETER(hPrinter);
    UNREFERENCED_PARAMETER(pDeviceName);
    UNREFERENCED_PARAMETER(pDevMode);

    switch (iDevCap)
    {
        case DC_PAPERS:
            for (i = 0; pwOutput && i < ARRAYSIZE(Papers); i++)
                pwOutput[i] = Papers[i].wPaper;
            return ARRAYSIZE(Papers);

        case DC_PAPERSIZE:
            for (i = 0; pptOutput && i < ARRAYSIZE(Papers); i++)
            {
                pptOutput[i].x = Papers[i].lWidth;
                pptOutput[i].y = Papers[i].lLength;
            }
            return ARRAYSIZE(Papers);

        case DC_PAPERNAMES:
            for (i = 0; pwszOutput && i < ARRAYSIZE(Papers); i++)
            {
                ZeroMemory(pwszOutput + i * PAPER_NAME_LENGTH, PAPER_NAME_LENGTH * sizeof(WCHAR));
                CopyName(pwszOutput + i * PAPER_NAME_LENGTH, Papers[i].pwszName, PAPER_NAME_LENGTH);
            }
            return ARRAYSIZE(Papers);

        case DC_ENUMRESOLUTIONS:
            if (plOutput)
            {
                plOutput[0] = DEFAULT_DPI;
                plOutput[1] = DEFAULT_DPI;
            }
            return 1;

        case DC_ORIENTATION:
            /* Landscape is portrait turned by this many degrees */
            return 90;

        case DC_COPIES:
            /* gdi32 spools one bitmap per page: an application makes its copies itself */
            return 1;

        case DC_COLLATE:
        case DC_DUPLEX:
            return 0;

        case DC_COLORDEVICE:
            return 1;

        case DC_FIELDS:
            return DRIVER_FIELDS;

        case DC_SIZE:
            return sizeof(DEVMODEW);

        case DC_EXTRA:
            return 0;

        case DC_VERSION:
            return DM_SPECVERSION;

        case DC_DRIVER:
            return DRIVER_VERSION;

        default:
            /* What Windows drivers return for an index they do not know is to be verified on Windows */
            return (DWORD)-1;
    }
}

LONG WINAPI
DrvDocumentPropertySheets(PPROPSHEETUI_INFO pPSUIInfo, LPARAM lParam)
{
    PDOCUMENTPROPERTYHEADER pHeader = (PDOCUMENTPROPERTYHEADER)lParam;
    DEVMODEW DevMode;

    /* The driver has no property pages */
    if (pPSUIInfo)
    {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return -1;
    }

    if (!pHeader || pHeader->cbSize < sizeof(*pHeader))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return -1;
    }

    if (!pHeader->pdmOut || !(pHeader->fMode & DM_OUT_BUFFER))
        return sizeof(DEVMODEW);

    if (pHeader->cbOut < sizeof(DEVMODEW))
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return -1;
    }

    GetDefaultDevMode(pHeader->hPrinter, pHeader->pszPrinterName, &DevMode);

    /* pdmIn and pdmOut may be the same buffer */
    if (pHeader->fMode & DM_IN_BUFFER)
        MergeDevMode(&DevMode, pHeader->pdmIn);

    CopyMemory(pHeader->pdmOut, &DevMode, sizeof(DevMode));
    return sizeof(DEVMODEW);
}

BOOL WINAPI
DrvConvertDevMode(PWSTR pPrinterName, PDEVMODEW pdmIn, PDEVMODEW pdmOut, PLONG pcbNeeded, DWORD fMode)
{
    HANDLE hPrinter = NULL;
    DEVMODEW DevMode;

    if (!pcbNeeded || (fMode != CDM_CONVERT && fMode != CDM_DRIVER_DEFAULT))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!pdmOut || *pcbNeeded < (LONG)sizeof(DEVMODEW))
    {
        *pcbNeeded = sizeof(DEVMODEW);
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (fMode == CDM_CONVERT && !pdmIn)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (pPrinterName)
        OpenPrinterW(pPrinterName, &hPrinter, NULL);

    /* The driver's default is without the printer's settings */
    if (fMode == CDM_DRIVER_DEFAULT)
    {
        InitDevMode(&DevMode, pPrinterName);
    }
    else
    {
        GetDefaultDevMode(hPrinter, pPrinterName, &DevMode);
        MergeDevMode(&DevMode, pdmIn);
    }

    if (hPrinter)
        ClosePrinter(hPrinter);

    CopyMemory(pdmOut, &DevMode, sizeof(DevMode));
    *pcbNeeded = sizeof(DevMode);
    return TRUE;
}
