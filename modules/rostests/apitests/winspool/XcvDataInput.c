/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for XcvData input that does not hold what the command reads
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winspool.h>

/* PortExists with an input that has no terminator inside cbInputData (and none after it in the caller's buffer):
 * answered as a name that does not exist - TRUE, status 0, 4 bytes needed, FALSE (Windows 10, measured) */
static void
TestUnterminatedName(HANDLE hXcv)
{
    static WCHAR Buffer[2048];
    static const DWORD s_Bytes[] = { 4 * sizeof(WCHAR), 2000 * sizeof(WCHAR) };
    BOOL bExists, bRet;
    DWORD cbNeeded, dwStatus, i;

    for (i = 0; i < _countof(Buffer); i++)
        Buffer[i] = L'X';
    CopyMemory(Buffer, L"COM1", 4 * sizeof(WCHAR));

    for (i = 0; i < _countof(s_Bytes); i++)
    {
        bExists = TRUE;
        cbNeeded = 0;
        dwStatus = 0xdeadbeef;
        bRet = XcvDataW(hXcv, L"PortExists", (PBYTE)Buffer, s_Bytes[i], (PBYTE)&bExists, sizeof(bExists), &cbNeeded, &dwStatus);
        ok(bRet, "%lu bytes: XcvDataW failed with %lu\n", s_Bytes[i], GetLastError());
        ok(dwStatus == ERROR_SUCCESS, "%lu bytes: status %lu\n", s_Bytes[i], dwStatus);
        ok(cbNeeded == sizeof(BOOL), "%lu bytes: needed %lu\n", s_Bytes[i], cbNeeded);
        ok(!bExists, "%lu bytes: the port exists\n", s_Bytes[i]);
    }

    /* PortIsValid with the same input: not measured, the answer is traced */
    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"PortIsValid", (PBYTE)Buffer, 4 * sizeof(WCHAR), NULL, 0, &cbNeeded, &dwStatus);
    trace("PortIsValid without a terminator: %d, status %lu\n", bRet, dwStatus);
}

static void
TestCommConfigSize(HANDLE hXcv)
{
    COMMCONFIG cc;
    DWORD cbNeeded = 0, dwStatus;
    BOOL bRet;

    ZeroMemory(&cc, sizeof(cc));

    /* VERIFY ON ORACLE: the status Windows gives for these two */

    /* fewer bytes than the fields before wcProviderData */
    cc.dwSize = sizeof(cc);
    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"SetDefaultCommConfig", (PBYTE)&cc, FIELD_OFFSET(COMMCONFIG, wcProviderData) - 1, NULL, 0, &cbNeeded, &dwStatus);
    ok(bRet, "short COMMCONFIG: XcvDataW failed with %lu\n", GetLastError());
    ok(dwStatus == ERROR_INVALID_PARAMETER, "short COMMCONFIG: status %lu\n", dwStatus);

    /* dwSize says more than was sent */
    cc.dwSize = sizeof(cc) + 0x1000;
    dwStatus = 0xdeadbeef;
    bRet = XcvDataW(hXcv, L"SetDefaultCommConfig", (PBYTE)&cc, sizeof(cc), NULL, 0, &cbNeeded, &dwStatus);
    ok(bRet, "large dwSize: XcvDataW failed with %lu\n", GetLastError());
    ok(dwStatus == ERROR_INVALID_PARAMETER, "large dwSize: status %lu\n", dwStatus);
}

START_TEST(XcvDataInput)
{
    WCHAR szName[] = L",XcvMonitor Local Port";
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, SERVER_ACCESS_ENUMERATE };
    static const WCHAR szLpt1[] = L"LPT1:";
    HANDLE hXcv = NULL;
    BOOL bExists = FALSE;
    DWORD cbNeeded = 0, dwStatus = 0xdeadbeef;

    if (!OpenPrinterW(szName, &hXcv, &Defaults))
    {
        skip("OpenPrinterW(%ls) failed with %lu\n", szName, GetLastError());
        return;
    }

    TestUnterminatedName(hXcv);
    TestCommConfigSize(hXcv);

    /* The spooler still answers */
    ok(XcvDataW(hXcv, L"PortExists", (PBYTE)szLpt1, sizeof(szLpt1), (PBYTE)&bExists, sizeof(bExists), &cbNeeded, &dwStatus),
       "PortExists(LPT1:) failed with %lu\n", GetLastError());
    ok(bExists, "PortExists(LPT1:) says the port does not exist (status %lu)\n", dwStatus);

    ClosePrinter(hXcv);
}
