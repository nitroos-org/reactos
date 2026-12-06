/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for OpenPrinterA/OpenPrinterW
 * COPYRIGHT:   Copyright 2015 Colin Finck (colin@reactos.org)
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

START_TEST(OpenPrinter)
{
    HANDLE hPrinter;

    // Give no handle at all, this has to fail
    SetLastError(0xDEADBEEF);
    ok(!OpenPrinterW(NULL, NULL, NULL), "OpenPrinterW returns TRUE!\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "OpenPrinterW returns error %lu!\n", GetLastError());

    // Open a handle to the local print server
    SetLastError(0xDEADBEEF);
    ok(OpenPrinterW(NULL, &hPrinter, NULL), "OpenPrinterW returns FALSE!\n");
    ok(GetLastError() == ERROR_SUCCESS, "OpenPrinterW returns error %lu!\n", GetLastError());
    ClosePrinter(hPrinter);

    // The print server handle has no "use" right: asking for printer use access alone is refused.
    // Windows refuses it with ERROR_ACCESS_DENIED and returns no handle (measured on the reference).
    {
        PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ACCESS_USE };
        WCHAR wszServer[MAX_COMPUTERNAME_LENGTH + 3] = L"\\\\";
        DWORD cchName = MAX_COMPUTERNAME_LENGTH + 1;

        hPrinter = (HANDLE)0x1234;
        SetLastError(0xDEADBEEF);
        ok(!OpenPrinterW(NULL, &hPrinter, &Defaults), "OpenPrinterW(NULL, PRINTER_ACCESS_USE) returns TRUE!\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "OpenPrinterW(NULL, PRINTER_ACCESS_USE) returns error %lu!\n", GetLastError());
        if (hPrinter && hPrinter != (HANDLE)0x1234)
            ClosePrinter(hPrinter);

        if (GetComputerNameW(wszServer + 2, &cchName))
        {
            hPrinter = (HANDLE)0x1234;
            SetLastError(0xDEADBEEF);
            ok(!OpenPrinterW(wszServer, &hPrinter, &Defaults), "OpenPrinterW(%ls, PRINTER_ACCESS_USE) returns TRUE!\n", wszServer);
            ok(GetLastError() == ERROR_ACCESS_DENIED, "OpenPrinterW(%ls, PRINTER_ACCESS_USE) returns error %lu!\n", wszServer, GetLastError());
            if (hPrinter && hPrinter != (HANDLE)0x1234)
                ClosePrinter(hPrinter);
        }
    }
}
