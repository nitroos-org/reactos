/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for XcvData commands of the local port monitor that take a port name
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

static HANDLE
OpenLocalPortXcv(void)
{
    WCHAR szName[] = L",XcvMonitor Local Port";
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, SERVER_ACCESS_ENUMERATE };
    HANDLE hXcv = NULL;

    if (!OpenPrinterW(szName, &hXcv, &Defaults))
    {
        skip("OpenPrinterW(%ls) failed with %lu\n", szName, GetLastError());
        return NULL;
    }

    return hXcv;
}

/* A port name with its terminator inside cbInputData, as the port dialogs send it */
static void
TestPortNames(HANDLE hXcv)
{
    static const WCHAR szLpt1[] = L"LPT1:";
    static const WCHAR szUnknown[] = L"K18NOPORT:";
    BOOL bExists;
    DWORD cbNeeded, dwStatus;
    BOOL bRet;

    bExists = FALSE;
    cbNeeded = 0;
    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"PortExists", (PBYTE)szLpt1, sizeof(szLpt1), (PBYTE)&bExists, sizeof(bExists), &cbNeeded, &dwStatus);
    ok(bRet, "PortExists(LPT1:) failed with %lu\n", GetLastError());
    ok(cbNeeded == sizeof(BOOL), "PortExists(LPT1:) needed %lu\n", cbNeeded);
    ok(bExists, "PortExists(LPT1:) says the port does not exist (status %lu)\n", dwStatus);

    bExists = TRUE;
    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"PortExists", (PBYTE)szUnknown, sizeof(szUnknown), (PBYTE)&bExists, sizeof(bExists), &cbNeeded, &dwStatus);
    ok(bRet, "PortExists(K18NOPORT:) failed with %lu\n", GetLastError());
    ok(!bExists, "PortExists(K18NOPORT:) says the port exists (status %lu)\n", dwStatus);

    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"PortIsValid", (PBYTE)szLpt1, sizeof(szLpt1), NULL, 0, &cbNeeded, &dwStatus);
    ok(bRet, "PortIsValid(LPT1:) failed with %lu\n", GetLastError());
    ok(dwStatus == ERROR_SUCCESS, "PortIsValid(LPT1:) status %lu\n", dwStatus);
}

START_TEST(XcvData)
{
    HANDLE hXcv = OpenLocalPortXcv();
    if (!hXcv)
        return;

    TestPortNames(hXcv);

    ClosePrinter(hXcv);
}
