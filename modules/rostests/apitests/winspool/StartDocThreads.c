/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test documents that are started at the same moment
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winspool.h>
#include <strsafe.h>

#ifdef _M_IX86
#define OWN_ENVIRONMENT L"Windows NT x86"
#else
#define OWN_ENVIRONMENT L"Windows x64"
#endif

#define TEST_DRIVER  L"StartDocThreads apitest driver"
#define TEST_PRINTER L"StartDocThreads apitest printer"
#define CLASS_DRIVER L"Microsoft PS Class Driver"
#define ROUNDS       200

typedef struct _STARTER
{
    HANDLE hPrinter;
    HANDLE hGo[2];
    HANDLE hStarted;
    DWORD dwJobID;
    DWORD dwError;
} STARTER, *PSTARTER;

static WCHAR g_szKey[512];
static WCHAR g_szOutput[MAX_PATH];
static volatile LONG g_bStop;

/* Starts one document each time an event is set. The two events take turns, so that each round starts once. */
static DWORD WINAPI
StarterThread(PVOID Param)
{
    PSTARTER Starter = Param;
    DOC_INFO_1W DocInfo = { (PWSTR)L"StartDocThreads", g_szOutput, (PWSTR)L"RAW" };

    ULONG Round;

    for (Round = 0;; Round++)
    {
        WaitForSingleObject(Starter->hGo[Round % 2], INFINITE);
        if (g_bStop)
            return 0;

        SetLastError(0xdeadbeef);
        Starter->dwJobID = StartDocPrinterW(Starter->hPrinter, 1, (PBYTE)&DocInfo);
        Starter->dwError = Starter->dwJobID ? ERROR_SUCCESS : GetLastError();
        SetEvent(Starter->hStarted);
    }
}

static BOOL
AddDriver(PCWSTR *Driver)
{
    static const DWORD Version = 3;
    BYTE Buffer[16384];
    DWORD cbNeeded = 0, cReturned = 0, i;
    HKEY hKey;

    /* The in-box class driver where it is there, otherwise one of our own on ReactOS */
    if (EnumPrinterDriversW(NULL, NULL, 2, Buffer, sizeof(Buffer), &cbNeeded, &cReturned))
    {
        for (i = 0; i < cReturned; i++)
        {
            if (!lstrcmpiW(((DRIVER_INFO_2W *)Buffer)[i].pName, CLASS_DRIVER))
            {
                *Driver = CLASS_DRIVER;
                return TRUE;
            }
        }
    }
    if (!is_reactos())
        return FALSE;

    StringCchPrintfW(g_szKey, _countof(g_szKey),
                     L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\%ls\\Drivers\\Version-3\\%ls",
                     OWN_ENVIRONMENT, TEST_DRIVER);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, g_szKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return FALSE;
    RegSetValueExW(hKey, L"Version", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version));
    RegSetValueExW(hKey, L"Driver", 0, REG_SZ, (const BYTE *)L"apitest_driver.dll", sizeof(L"apitest_driver.dll"));
    RegSetValueExW(hKey, L"Data File", 0, REG_SZ, (const BYTE *)L"apitest_data.dat", sizeof(L"apitest_data.dat"));
    RegSetValueExW(hKey, L"Configuration File", 0, REG_SZ, (const BYTE *)L"apitest_config.dll",
                   sizeof(L"apitest_config.dll"));
    RegCloseKey(hKey);
    *Driver = TEST_DRIVER;
    return TRUE;
}

START_TEST(StartDocThreads)
{
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    PRINTER_INFO_2W Info = { 0 };
    STARTER Starters[2] = { { 0 } };
    HANDLE hThreads[2] = { NULL, NULL }, hStarted[2], hGo[2], hPrinter;
    WCHAR szPrinter[64], szTemp[MAX_PATH];
    PCWSTR Driver = NULL;
    DWORD dwStart;
    ULONG Round = 0, cFailed = 0, cSame = 0, i;

    if (!AddDriver(&Driver))
    {
        skip("No driver to add a printer with\n");
        return;
    }

    GetTempPathW(_countof(szTemp), szTemp);
    GetTempFileNameW(szTemp, L"sdt", 0, g_szOutput);
    StringCchPrintfW(szPrinter, _countof(szPrinter), L"%ls %08lx", TEST_PRINTER,
                     GetTickCount() ^ (GetCurrentProcessId() << 16));

    Info.pPrinterName = szPrinter;
    Info.pPortName = (PWSTR)L"FILE:";
    Info.pDriverName = (PWSTR)Driver;
    Info.pPrintProcessor = (PWSTR)L"winprint";
    Info.pDatatype = (PWSTR)L"RAW";
    SetLastError(0xdeadbeef);
    hPrinter = AddPrinterW(NULL, 2, (BYTE *)&Info);
    ok(hPrinter != NULL, "AddPrinterW failed with %lu\n", GetLastError());
    if (!hPrinter)
        goto Done;

    /* A manual reset event releases both threads together */
    hGo[0] = CreateEventW(NULL, TRUE, FALSE, NULL);
    hGo[1] = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < 2; i++)
    {
        ok(OpenPrinterW(szPrinter, &Starters[i].hPrinter, &Defaults), "OpenPrinterW failed with %lu\n", GetLastError());
        Starters[i].hGo[0] = hGo[0];
        Starters[i].hGo[1] = hGo[1];
        hStarted[i] = Starters[i].hStarted = CreateEventW(NULL, FALSE, FALSE, NULL);
        hThreads[i] = CreateThread(NULL, 0, StarterThread, &Starters[i], 0, NULL);
        ok(hThreads[i] != NULL, "CreateThread failed with %lu\n", GetLastError());
    }

    dwStart = GetTickCount();
    for (Round = 0; Round < ROUNDS && GetTickCount() - dwStart < 20000; Round++)
    {
        SetEvent(hGo[Round % 2]);
        if (WaitForMultipleObjects(2, hStarted, TRUE, 30000) != WAIT_OBJECT_0)
        {
            ok(0, "Round %lu: StartDocPrinterW did not return\n", Round);
            goto Done;
        }
        /* Both threads wait for the other event now, or are about to */
        ResetEvent(hGo[Round % 2]);

        for (i = 0; i < 2; i++)
        {
            if (!Starters[i].dwJobID)
            {
                if (!cFailed)
                    trace("Round %lu: StartDocPrinterW failed with %lu\n", Round, Starters[i].dwError);
                cFailed++;
            }
        }
        /* Both documents are still open here */
        if (Starters[0].dwJobID && Starters[0].dwJobID == Starters[1].dwJobID)
            cSame++;

        for (i = 0; i < 2; i++)
        {
            if (Starters[i].dwJobID)
                ok(AbortPrinter(Starters[i].hPrinter), "AbortPrinter failed with %lu\n", GetLastError());
        }
    }

    ok(Round > 0, "No round ran\n");
    ok(!cFailed, "%lu of %lu documents did not start\n", cFailed, Round * 2);
    ok(!cSame, "%lu times two documents got one ID\n", cSame);
    trace("%lu rounds\n", Round);

    InterlockedExchange(&g_bStop, 1);
    SetEvent(hGo[0]);
    SetEvent(hGo[1]);
    for (i = 0; i < 2; i++)
    {
        WaitForSingleObject(hThreads[i], 10000);
        CloseHandle(hThreads[i]);
        CloseHandle(hStarted[i]);
        ClosePrinter(Starters[i].hPrinter);
    }
    CloseHandle(hGo[0]);
    CloseHandle(hGo[1]);

Done:
    if (hPrinter)
    {
        ok(DeletePrinter(hPrinter), "DeletePrinter failed with %lu\n", GetLastError());
        ClosePrinter(hPrinter);
    }
    if (*g_szKey)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, g_szKey);
    DeleteFileW(g_szOutput);
}
