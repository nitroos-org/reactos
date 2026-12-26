/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     winspool.drv exports the driver package and printer connection functions, and a driver package
 *              that does not exist is not installed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

typedef HRESULT (WINAPI *PINSTALLA)(LPCSTR, LPCSTR, LPCSTR, LPCSTR, DWORD);
typedef HRESULT (WINAPI *PINSTALLW)(LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, DWORD);
typedef BOOL (WINAPI *POPENPRINTER2W)(LPWSTR, HANDLE *, PVOID, PVOID);

/* The number of installed printer drivers, or -1 when they cannot be listed */
static int
CountDrivers(void)
{
    DWORD Needed = 0, Returned = 0;
    PBYTE Buffer;
    int Count = -1;

    if (EnumPrinterDriversW(NULL, NULL, 1, NULL, 0, &Needed, &Returned))
        return Returned;
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return -1;
    Buffer = HeapAlloc(GetProcessHeap(), 0, Needed);
    if (Buffer && EnumPrinterDriversW(NULL, NULL, 1, Buffer, Needed, &Needed, &Returned))
        Count = Returned;
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Count;
}

START_TEST(PrinterDriverPackage)
{
    static const char *Names[] =
    {
        "AddPrinterConnection2A", "AddPrinterConnection2W",
        "DeletePrinterDriverPackageA", "DeletePrinterDriverPackageW",
        "GetCorePrinterDriversA", "GetCorePrinterDriversW",
        "GetPrinterDriver2A", "GetPrinterDriver2W",
        "GetPrinterDriverPackagePathA", "GetPrinterDriverPackagePathW",
        "InstallPrinterDriverFromPackageA", "InstallPrinterDriverFromPackageW",
        "OpenPrinter2A", "OpenPrinter2W",
        "ReportJobProcessingProgress",
    };
    HMODULE hWinspool = LoadLibraryW(L"winspool.drv");
    PINSTALLA pInstallA;
    PINSTALLW pInstallW;
    POPENPRINTER2W pOpen2W;
    HANDLE hPrinter, hPrinter2;
    int Before, i;
    BOOL Opened, Opened2;
    HRESULT hr;

    ok(hWinspool != NULL, "Could not load winspool.drv, error %lu\n", GetLastError());
    if (!hWinspool)
        return;

    /* A program that imports one of these does not load without the export */
    for (i = 0; i < ARRAYSIZE(Names); i++)
        ok(GetProcAddress(hWinspool, Names[i]) != NULL, "%s is not exported\n", Names[i]);

    pInstallA = (PINSTALLA)GetProcAddress(hWinspool, "InstallPrinterDriverFromPackageA");
    pInstallW = (PINSTALLW)GetProcAddress(hWinspool, "InstallPrinterDriverFromPackageW");
    pOpen2W = (POPENPRINTER2W)GetProcAddress(hWinspool, "OpenPrinter2W");

    Before = CountDrivers();
    if (pInstallW)
    {
        hr = pInstallW(NULL, NULL, L"No such printer driver 7f3a", NULL, 0);
        ok(hr == HRESULT_FROM_WIN32(ERROR_UNKNOWN_PRINTER_DRIVER), "a driver that is in no package: 0x%08lx\n", hr);
        hr = pInstallW(NULL, L"C:\\no\\such\\folder\\package.inf", L"No such printer driver 7f3a", NULL, 0);
        ok(hr == E_INVALIDARG, "a missing INF: 0x%08lx\n", hr);
    }
    if (pInstallA)
    {
        hr = pInstallA(NULL, "C:\\no\\such\\folder\\package.inf", "No such printer driver 7f3a", NULL, 0);
        ok(FAILED(hr), "a missing INF (ANSI): 0x%08lx\n", hr);
    }
    ok(CountDrivers() == Before, "the printer drivers changed: %d, before %d\n", CountDrivers(), Before);

    /* without options it opens what OpenPrinter opens: here the print server itself */
    if (pOpen2W)
    {
        hPrinter = hPrinter2 = NULL;
        Opened = OpenPrinterW(NULL, &hPrinter, NULL);
        Opened2 = pOpen2W(NULL, &hPrinter2, NULL, NULL);
        ok(Opened2 == Opened, "OpenPrinter2W returned %d, OpenPrinterW %d\n", Opened2, Opened);
        if (Opened)
            ClosePrinter(hPrinter);
        if (Opened2)
            ClosePrinter(hPrinter2);
    }

    FreeLibrary(hWinspool);
}
