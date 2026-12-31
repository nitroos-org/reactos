/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A printer of the test, and running a part of a test as a standard user
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "SpoolerTest.h"

#ifdef _M_IX86
#define OWN_ENVIRONMENT L"Windows NT x86"
#else
#define OWN_ENVIRONMENT L"Windows x64"
#endif

#define SCRATCH_DRIVER L"Spooler apitest driver"
#define SCRATCH_DRIVER_KEY \
    L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\" OWN_ENVIRONMENT L"\\Drivers\\Version-3\\" SCRATCH_DRIVER

static PSID
GetAdministratorsSid(void)
{
    static BYTE Buffer[SECURITY_MAX_SID_SIZE];
    DWORD cbSid = sizeof(Buffer);

    return CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Buffer, &cbSid) ? (PSID)Buffer : NULL;
}

BOOL
IsAdministrator(void)
{
    BOOL bMember = FALSE;

    return CheckTokenMembership(NULL, GetAdministratorsSid(), &bMember) && bMember;
}

HANDLE
AddScratchPrinter(PCWSTR pwszPrinter, PCWSTR pwszPort)
{
    static const DWORD Version = 3;

    HANDLE hPrinter;
    HKEY hKey;
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    PRINTER_INFO_2W Info = { 0 };

    if (!is_reactos())
    {
        skip("The test does not install a driver here\n");
        return NULL;
    }

    /* One that an ended run left behind */
    if (OpenPrinterW((PWSTR)pwszPrinter, &hPrinter, &Defaults))
    {
        DeletePrinter(hPrinter);
        ClosePrinter(hPrinter);
    }

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, SCRATCH_DRIVER_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL) != ERROR_SUCCESS)
    {
        skip("The driver key cannot be created\n");
        return NULL;
    }
    RegSetValueExW(hKey, L"Version", 0, REG_DWORD, (const BYTE*)&Version, sizeof(Version));
    RegSetValueExW(hKey, L"Driver", 0, REG_SZ, (const BYTE*)L"apitest_driver.dll", sizeof(L"apitest_driver.dll"));
    RegSetValueExW(hKey, L"Data File", 0, REG_SZ, (const BYTE*)L"apitest_data.dat", sizeof(L"apitest_data.dat"));
    RegSetValueExW(hKey, L"Configuration File", 0, REG_SZ, (const BYTE*)L"apitest_config.dll", sizeof(L"apitest_config.dll"));
    RegCloseKey(hKey);

    Info.pPrinterName = (PWSTR)pwszPrinter;
    Info.pPortName = (PWSTR)pwszPort;
    Info.pDriverName = (PWSTR)SCRATCH_DRIVER;
    Info.pPrintProcessor = (PWSTR)L"winprint";
    Info.pDatatype = (PWSTR)L"RAW";
    hPrinter = AddPrinterW(NULL, 2, (PBYTE)&Info);
    ok(hPrinter != NULL, "AddPrinterW on port %ls failed with error %lu\n", pwszPort, GetLastError());
    if (!hPrinter)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, SCRATCH_DRIVER_KEY);

    return hPrinter;
}

void
DeleteScratchPrinter(HANDLE hPrinter)
{
    ok(DeletePrinter(hPrinter), "DeletePrinter failed with error %lu\n", GetLastError());
    ok(ClosePrinter(hPrinter), "ClosePrinter failed with error %lu\n", GetLastError());
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, SCRATCH_DRIVER_KEY);
}

static void
RunPart(HANDLE hToken, PCSTR pszTest, PCSTR pszPart, PCSTR pszArgument)
{
    BOOL bResult;
    CHAR szCommandLine[2 * MAX_PATH];
    CHAR szFileName[MAX_PATH];
    PROCESS_INFORMATION Process;
    STARTUPINFOA Startup = { sizeof(Startup) };

    GetModuleFileNameA(NULL, szFileName, _countof(szFileName));
    StringCchPrintfA(szCommandLine, _countof(szCommandLine), "\"%s\" %s %s \"%s\"", szFileName, pszTest, pszPart, pszArgument);

    if (hToken)
        bResult = CreateProcessAsUserA(hToken, NULL, szCommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process);
    else
        bResult = CreateProcessA(NULL, szCommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process);

    ok(bResult, "Part %s was not started, error %lu\n", pszPart, GetLastError());
    if (!bResult)
        return;

    winetest_wait_child_process(Process.hProcess);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

void
RunAsStandardUser(PCSTR pszTest, PCSTR pszPart, PCSTR pszArgument)
{
    HANDLE hProcessToken;
    HANDLE hToken = NULL;
    SID_AND_ATTRIBUTES Disable = { GetAdministratorsSid(), 0 };

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &hProcessToken))
    {
        skip("OpenProcessToken failed with error %lu\n", GetLastError());
        return;
    }

    if (CreateRestrictedToken(hProcessToken, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &hToken))
    {
        RunPart(hToken, pszTest, pszPart, pszArgument);
        CloseHandle(hToken);
    }
    else
    {
        skip("CreateRestrictedToken failed with error %lu\n", GetLastError());
    }

    CloseHandle(hProcessToken);
}

void
RunAsSelf(PCSTR pszTest, PCSTR pszPart, PCSTR pszArgument)
{
    RunPart(NULL, pszTest, pszPart, pszArgument);
}

PCSTR
GetTestPart(PCSTR* ppszArgument)
{
    char** argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc < 4)
        return NULL;

    *ppszArgument = argv[3];
    return argv[2];
}

BOOL
IsPortListed(PCWSTR pwszPort)
{
    BOOL bFound = FALSE;
    DWORD cbNeeded = 0, cReturned = 0, i;
    PPORT_INFO_1W pPorts;

    EnumPortsW(NULL, 1, NULL, 0, &cbNeeded, &cReturned);
    pPorts = HeapAlloc(GetProcessHeap(), 0, cbNeeded + 1);
    if (!pPorts)
        return FALSE;

    if (EnumPortsW(NULL, 1, (PBYTE)pPorts, cbNeeded, &cbNeeded, &cReturned))
    {
        for (i = 0; i < cReturned; i++)
        {
            if (!lstrcmpiW(pPorts[i].pName, pwszPort))
                bFound = TRUE;
        }
    }
    else
    {
        ok(FALSE, "EnumPortsW failed with error %lu\n", GetLastError());
    }

    HeapFree(GetProcessHeap(), 0, pPorts);
    return bFound;
}
