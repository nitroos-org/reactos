/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test what is listed and what is accepted right after a printer has been deleted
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

#define TEST_DRIVER  L"DeletedPrinter apitest driver"
#define TEST_PRINTER L"DeletedPrinter apitest printer"
#define CLASS_DRIVER L"Microsoft PS Class Driver"

static WCHAR g_szPrinter[64];
static WCHAR g_szKey[512];
static BOOL g_bKeyCreated;

static BOOL
IsListed(DWORD Level, PCWSTR Name)
{
    BYTE *Buffer;
    DWORD cbNeeded = 0, cReturned = 0, i;
    BOOL Found = FALSE;

    if (Level == 4)
        EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, NULL, 0, &cbNeeded, &cReturned);
    else
        EnumPrinterDriversW(NULL, NULL, 2, NULL, 0, &cbNeeded, &cReturned);
    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbNeeded + 16);
    if (!Buffer)
        return FALSE;

    if (Level == 4)
    {
        if (EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, Buffer, cbNeeded, &cbNeeded, &cReturned))
        {
            for (i = 0; i < cReturned; i++)
            {
                PCWSTR Got = ((PRINTER_INFO_4W *)Buffer)[i].pPrinterName;
                Found |= Got && !lstrcmpiW(Got, Name);
            }
        }
    }
    else
    {
        if (EnumPrinterDriversW(NULL, NULL, 2, Buffer, cbNeeded, &cbNeeded, &cReturned))
        {
            for (i = 0; i < cReturned; i++)
            {
                PCWSTR Got = ((DRIVER_INFO_2W *)Buffer)[i].pName;
                Found |= Got && !lstrcmpiW(Got, Name);
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Found;
}

static HANDLE
AddTestPrinter(PCWSTR Driver)
{
    PRINTER_INFO_2W Info = { 0 };

    Info.pPrinterName = g_szPrinter;
    Info.pPortName = (PWSTR)L"FILE:";
    Info.pDriverName = (PWSTR)Driver;
    Info.pPrintProcessor = (PWSTR)L"winprint";
    Info.pDatatype = (PWSTR)L"RAW";
    return AddPrinterW(NULL, 2, (BYTE *)&Info);
}

static void
RemoveLeftovers(void)
{
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    PRINTER_INFO_4W *Printers;
    DWORD cbNeeded = 0, cPrinters = 0, k;
    HANDLE hPrinter;

    EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, NULL, 0, &cbNeeded, &cPrinters);
    Printers = HeapAlloc(GetProcessHeap(), 0, cbNeeded + 1);
    if (Printers && EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, (BYTE *)Printers, cbNeeded, &cbNeeded, &cPrinters))
    {
        for (k = 0; k < cPrinters; k++)
        {
            if (wcsncmp(Printers[k].pPrinterName, TEST_PRINTER, wcslen(TEST_PRINTER)) ||
                !OpenPrinterW(Printers[k].pPrinterName, &hPrinter, &Defaults))
            {
                continue;
            }
            DeletePrinter(hPrinter);
            ClosePrinter(hPrinter);
        }
    }
    if (Printers)
        HeapFree(GetProcessHeap(), 0, Printers);

    StringCchPrintfW(g_szKey, _countof(g_szKey),
                     L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\%ls\\Drivers\\Version-3\\%ls",
                     OWN_ENVIRONMENT, TEST_DRIVER);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, g_szKey);
}

/* The driver of the test: the in-box class driver where it is there, otherwise one of our own on ReactOS */
static PCWSTR
ChooseDriver(void)
{
    static const DWORD Version = 3;
    HKEY hKey;

    if (IsListed(2, CLASS_DRIVER))
        return CLASS_DRIVER;
    if (!is_reactos())
        return NULL;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, g_szKey, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return NULL;
    g_bKeyCreated = TRUE;
    RegSetValueExW(hKey, L"Version", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version));
    RegSetValueExW(hKey, L"Driver", 0, REG_SZ, (const BYTE *)L"apitest_driver.dll", sizeof(L"apitest_driver.dll"));
    RegSetValueExW(hKey, L"Data File", 0, REG_SZ, (const BYTE *)L"apitest_data.dat", sizeof(L"apitest_data.dat"));
    RegSetValueExW(hKey, L"Configuration File", 0, REG_SZ, (const BYTE *)L"apitest_config.dll",
                   sizeof(L"apitest_config.dll"));
    RegCloseKey(hKey);
    return TEST_DRIVER;
}

static volatile LONG g_bStop;
static volatile LONG g_cReads;
static volatile LONG g_cBadOpen;

/* Lists the printers and opens and closes the printer by its name over and over */
static DWORD WINAPI
ReaderThread(PVOID Param)
{
    while (!g_bStop)
    {
        DWORD cbNeeded = 0, cReturned = 0;
        BYTE *Buffer;
        HANDLE hPrinter;

        EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, NULL, 0, &cbNeeded, &cReturned);
        Buffer = HeapAlloc(GetProcessHeap(), 0, cbNeeded + 1);
        if (Buffer)
        {
            EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, Buffer, cbNeeded, &cbNeeded, &cReturned);
            HeapFree(GetProcessHeap(), 0, Buffer);
        }

        if (OpenPrinterW(g_szPrinter, &hPrinter, NULL))
            ClosePrinter(hPrinter);
        else if (GetLastError() != ERROR_INVALID_PRINTER_NAME)
            InterlockedIncrement(&g_cBadOpen);
        InterlockedIncrement(&g_cReads);
    }
    return 0;
}

/* The printer is deleted and added again while another thread lists and opens printers */
static void
TestDeleteAndAddWhileListed(PCWSTR Driver)
{
    HANDLE hThread, hPrinter;
    DWORD Start = GetTickCount();
    ULONG i;

    g_bStop = 0;
    g_cReads = 0;
    g_cBadOpen = 0;
    hThread = CreateThread(NULL, 0, ReaderThread, NULL, 0, NULL);
    if (!hThread)
    {
        skip("CreateThread failed with %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < 200 && GetTickCount() - Start < 15000; i++)
    {
        hPrinter = AddTestPrinter(Driver);
        ok(hPrinter != NULL, "Round %lu: AddPrinterW failed with %lu\n", i, GetLastError());
        if (!hPrinter)
            break;
        ok(DeletePrinter(hPrinter), "Round %lu: DeletePrinter failed with %lu\n", i, GetLastError());
        ClosePrinter(hPrinter);
    }

    InterlockedExchange(&g_bStop, 1);
    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    ok(g_cReads > 0, "The reader never ran\n");
    ok(!g_cBadOpen, "%ld opens failed with another error than a missing printer\n", g_cBadOpen);
}

START_TEST(DeletedPrinter)
{
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    HANDLE hFirst, hSecond = NULL, hOpen;
    PCWSTR Driver;
    BOOL Ret;

    RemoveLeftovers();
    Driver = ChooseDriver();
    if (!Driver)
    {
        skip("No driver to add a printer with\n");
        return;
    }

    StringCchPrintfW(g_szPrinter, _countof(g_szPrinter), L"%ls %08lx", TEST_PRINTER,
                     GetTickCount() ^ (GetCurrentProcessId() << 16));

    SetLastError(0xdeadbeef);
    hFirst = AddTestPrinter(Driver);
    ok(hFirst != NULL, "AddPrinterW failed with %lu\n", GetLastError());
    if (!hFirst)
        goto Done;
    ok(IsListed(4, g_szPrinter), "The printer is not listed after it was added\n");

    /* Its name is taken as long as it is there (not measured on Windows) */
    if (is_reactos())
    {
        SetLastError(0xdeadbeef);
        hSecond = AddTestPrinter(Driver);
        ok(!hSecond, "AddPrinterW with the name of a printer succeeded\n");
        if (hSecond)
        {
            ClosePrinter(hSecond);
            hSecond = NULL;
        }
    }

    /* Deleted: gone from the list and not open to others, the driver stays listed */
    Ret = DeletePrinter(hFirst);
    ok(Ret, "DeletePrinter failed with %lu\n", GetLastError());
    ok(!IsListed(4, g_szPrinter), "The printer is still listed after it was deleted\n");
    SetLastError(0xdeadbeef);
    hOpen = NULL;
    Ret = OpenPrinterW(g_szPrinter, &hOpen, NULL);
    ok(!Ret && GetLastError() == ERROR_INVALID_PRINTER_NAME, "OpenPrinterW of a deleted printer: %d, error %lu\n", Ret,
       GetLastError());
    if (Ret)
        ClosePrinter(hOpen);
    ok(IsListed(2, Driver), "The driver is not listed after the printer was deleted\n");

    /* The name is free again at once */
    SetLastError(0xdeadbeef);
    hSecond = AddTestPrinter(Driver);
    ok(hSecond != NULL, "AddPrinterW with the name of a deleted printer failed with %lu\n", GetLastError());
    if (hSecond)
    {
        ok(IsListed(4, g_szPrinter), "The printer is not listed after it was added again\n");
        ok(IsListed(2, Driver), "The driver is not listed after the printer was added again\n");

        /* The handle of the deleted printer does not reach the new one */
        if (is_reactos())
        {
            DWORD dwType, cbNeeded, Value = 1, Got;

            SetLastError(0xdeadbeef);
            Ret = DeletePrinter(hFirst);
            ok(!Ret, "DeletePrinter with the handle of the deleted printer succeeded\n");
            ok(IsListed(4, g_szPrinter), "The new printer is gone after the old handle was used\n");

            /* Data of the new printer is not read through the old handle */
            if (SetPrinterDataExW(hSecond, L"PrinterDriverData", L"apitest", REG_DWORD, (BYTE *)&Value,
                                  sizeof(Value)) == ERROR_SUCCESS)
            {
                Got = GetPrinterDataExW(hFirst, L"PrinterDriverData", L"apitest", &dwType, (BYTE *)&Value,
                                        sizeof(Value), &cbNeeded);
                ok(Got == ERROR_FILE_NOT_FOUND, "GetPrinterDataExW with the handle of the deleted printer returned %lu\n", Got);
            }
        }

        Ret = OpenPrinterW(g_szPrinter, &hOpen, &Defaults);
        ok(Ret, "OpenPrinterW of the new printer failed with %lu\n", GetLastError());
        if (Ret)
        {
            ok(DeletePrinter(hOpen), "DeletePrinter of the new printer failed with %lu\n", GetLastError());
            ClosePrinter(hOpen);
        }
        ok(!IsListed(4, g_szPrinter), "The new printer is still listed after it was deleted\n");

        TestDeleteAndAddWhileListed(Driver);
    }

Done:
    if (hSecond)
        ClosePrinter(hSecond);
    if (hFirst)
        ClosePrinter(hFirst);
    RemoveLeftovers();
}
