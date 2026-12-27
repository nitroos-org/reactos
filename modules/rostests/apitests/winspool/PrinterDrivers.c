/*
 * PROJECT:     ReactOS Print Spooler DLL API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test that GetPrinterDriverW and EnumPrinterDriversW return the files a driver is registered with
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

static const struct
{
    PCWSTR Name;
    PCWSTR Directory;
} Environments[] =
{
    { L"Windows x64", L"x64" },
    { L"Windows NT x86", L"w32x86" },
};

static const DWORD Levels[] = { 2, 3, 6, 8 };

/* The values that are returned as they stand, and no string for an empty one */
enum { HelpFile, Monitor, Datatype, Manufacturer, OemUrl, HardwareId, Provider, PrintProcessor, ValueCount };

static const struct
{
    PCWSTR Value;
    PCWSTR Own;      /* What the test registers */
    DWORD Level;     /* The first level with the member */
    DWORD Offset;
} Values[ValueCount] =
{
    { L"Help File", L"", 3, FIELD_OFFSET(DRIVER_INFO_8W, pHelpFile) },
    { L"Monitor", L"", 3, FIELD_OFFSET(DRIVER_INFO_8W, pMonitorName) },
    { L"Datatype", L"", 3, FIELD_OFFSET(DRIVER_INFO_8W, pDefaultDataType) },
    { L"Manufacturer", L"apitest manufacturer", 6, FIELD_OFFSET(DRIVER_INFO_8W, pszMfgName) },
    { L"OEM URL", L"", 6, FIELD_OFFSET(DRIVER_INFO_8W, pszOEMUrl) },
    { L"HardwareID", L"apitest_hardware", 6, FIELD_OFFSET(DRIVER_INFO_8W, pszHardwareID) },
    { L"Provider", L"apitest provider", 6, FIELD_OFFSET(DRIVER_INFO_8W, pszProvider) },
    { L"Print Processor", L"apitest processor", 8, FIELD_OFFSET(DRIVER_INFO_8W, pszPrintProcessor) },
};

typedef struct
{
    BOOL Registered;
    BOOL Created;
    WCHAR Key[512];
    WCHAR Driver[MAX_PATH], DataFile[MAX_PATH], ConfigFile[MAX_PATH], Dependent[MAX_PATH];
    DWORD Version;
    BOOL Present[ValueCount];
    WCHAR Value[ValueCount][MAX_PATH];
} REGISTRATION;

static void
SetString(HKEY hKey, PCWSTR Name, DWORD Type, PCWSTR Data, DWORD cbData)
{
    RegSetValueExW(hKey, Name, 0, Type, (const BYTE *)Data, cbData);
}

/* The path of a file the registry names, as the spooler returns it */
static void
FullPath(PWSTR Path, PCWSTR Directory, PCWSTR File)
{
    WCHAR SystemDirectory[MAX_PATH];

    GetSystemDirectoryW(SystemDirectory, _countof(SystemDirectory));
    if (wcschr(File, L'\\'))
        StringCchCopyW(Path, MAX_PATH, File);
    else
        StringCchPrintfW(Path, MAX_PATH, L"%ls\\spool\\drivers\\%ls\\3\\%ls", SystemDirectory, Directory, File);
}

static void
ReadFileValue(HKEY hKey, PCWSTR Name, PCWSTR Directory, PWSTR Path)
{
    WCHAR Data[MAX_PATH] = { 0 };
    DWORD cbData = sizeof(Data) - 2 * sizeof(WCHAR);

    Path[0] = 0;
    if (RegQueryValueExW(hKey, Name, NULL, NULL, (BYTE *)Data, &cbData) == ERROR_SUCCESS && Data[0])
        FullPath(Path, Directory, Data);
}

/*
 * On ReactOS the test brings a driver registration and a printer of its own, so
 * that what it leaves behind when it dies cannot affect another driver, and
 * removes such leftovers when it starts. On Windows it only reads what the
 * default printer has.
 */
#define TEST_DRIVER  L"PrinterDrivers apitest driver"
#define TEST_PRINTER L"PrinterDrivers apitest printer"

/* The spooler keeps the name of a deleted printer until it restarts: every run has its own */
static WCHAR g_szTestPrinter[64];

static void
RemoveLeftovers(void)
{
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, PRINTER_ALL_ACCESS };
    WCHAR Key[MAX_PATH];
    PRINTER_INFO_4W *Printers;
    DWORD cbNeeded = 0, cPrinters = 0, k;
    HANDLE hPrinter;
    ULONG i;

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
            ok(DeletePrinter(hPrinter), "DeletePrinter failed with %lu\n", GetLastError());
            ClosePrinter(hPrinter);
        }
    }
    if (Printers)
        HeapFree(GetProcessHeap(), 0, Printers);

    for (i = 0; i < _countof(Environments); i++)
    {
        StringCchPrintfW(Key, _countof(Key),
                         L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\%ls\\Drivers\\Version-3\\%ls",
                         Environments[i].Name, TEST_DRIVER);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, Key);
    }
}

static BOOL
AddTestPrinter(void)
{
    PRINTER_INFO_2W Info = { 0 };
    HANDLE hPrinter;

    StringCchPrintfW(g_szTestPrinter, _countof(g_szTestPrinter), L"%ls %08lx", TEST_PRINTER,
                     GetTickCount() ^ (GetCurrentProcessId() << 16));
    Info.pPrinterName = g_szTestPrinter;
    Info.pPortName = (PWSTR)L"LPT1:";
    Info.pDriverName = (PWSTR)TEST_DRIVER;
    Info.pPrintProcessor = (PWSTR)L"winprint";
    Info.pDatatype = (PWSTR)L"RAW";

    hPrinter = AddPrinterW(NULL, 2, (BYTE *)&Info);
    ok(hPrinter != NULL, "AddPrinterW failed with %lu\n", GetLastError());
    if (hPrinter)
        ClosePrinter(hPrinter);
    return hPrinter != NULL;
}

/* Uses the registration there is, and on ReactOS makes one where there is none */
static void
Register(REGISTRATION *Registration, ULONG Environment, PCWSTR DriverName)
{
    static const WCHAR Dependent[] = L"apitest_a.dll\0apitest_b.dll\0";
    static const DWORD Version = 3;
    DWORD Disposition, cbData = sizeof(Registration->Version);
    HKEY hKey;
    ULONG i;

    StringCchPrintfW(Registration->Key, _countof(Registration->Key),
                     L"SYSTEM\\CurrentControlSet\\Control\\Print\\Environments\\%ls\\Drivers\\Version-3\\%ls",
                     Environments[Environment].Name, DriverName);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Registration->Key, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        if (!is_reactos())
            return;

        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Registration->Key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey,
                            &Disposition) != ERROR_SUCCESS)
        {
            return;
        }
        Registration->Created = TRUE;
        RegSetValueExW(hKey, L"Version", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version));
        SetString(hKey, L"Driver", REG_SZ, L"apitest_driver.dll", sizeof(L"apitest_driver.dll"));
        SetString(hKey, L"Data File", REG_SZ, L"apitest_data.dat", sizeof(L"apitest_data.dat"));
        SetString(hKey, L"Configuration File", REG_SZ, L"apitest_config.dll", sizeof(L"apitest_config.dll"));
        SetString(hKey, L"Dependent Files", REG_MULTI_SZ, Dependent, sizeof(Dependent));
        for (i = 0; i < ValueCount; i++)
            SetString(hKey, Values[i].Value, REG_SZ, Values[i].Own, (wcslen(Values[i].Own) + 1) * sizeof(WCHAR));
    }

    Registration->Registered = TRUE;
    RegQueryValueExW(hKey, L"Version", NULL, NULL, (BYTE *)&Registration->Version, &cbData);
    ReadFileValue(hKey, L"Driver", Environments[Environment].Directory, Registration->Driver);
    ReadFileValue(hKey, L"Data File", Environments[Environment].Directory, Registration->DataFile);
    ReadFileValue(hKey, L"Configuration File", Environments[Environment].Directory, Registration->ConfigFile);
    /* The first of the dependent files */
    ReadFileValue(hKey, L"Dependent Files", Environments[Environment].Directory, Registration->Dependent);
    for (i = 0; i < ValueCount; i++)
    {
        cbData = sizeof(Registration->Value[i]) - sizeof(WCHAR);
        Registration->Present[i] = RegQueryValueExW(hKey, Values[i].Value, NULL, NULL,
                                                    (BYTE *)Registration->Value[i], &cbData) == ERROR_SUCCESS;
    }
    /* A help file is a file of the driver directory */
    if (Registration->Present[HelpFile] && Registration->Value[HelpFile][0])
        ReadFileValue(hKey, L"Help File", Environments[Environment].Directory, Registration->Value[HelpFile]);
    RegCloseKey(hKey);
}

static void
Unregister(REGISTRATION *Registration)
{
    if (Registration->Created)
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, Registration->Key);
    Registration->Created = FALSE;
}

static void
CheckString(PCWSTR Got, PCWSTR Expected, PCSTR What, PCWSTR Environment, DWORD Level)
{
    ok(Got && !lstrcmpiW(Got, Expected), "%s, level %lu, %s is %s, expected %s\n", wine_dbgstr_w(Environment), Level,
       What, wine_dbgstr_w(Got), wine_dbgstr_w(Expected));
}

/* The members that levels 2, 3, 6 and 8 share, and those of the higher ones */
static void
CheckDriver(const DRIVER_INFO_3W *Info, DWORD Level, ULONG Environment, const REGISTRATION *Registration)
{
    PCWSTR Name = Environments[Environment].Name;
    ULONG i;

    ok(Info->cVersion == Registration->Version, "%s, level %lu, version %lu\n", wine_dbgstr_w(Name), Level,
       Info->cVersion);
    CheckString(Info->pEnvironment, Name, "environment", Name, Level);
    CheckString(Info->pDriverPath, Registration->Driver, "driver", Name, Level);
    CheckString(Info->pDataFile, Registration->DataFile, "data file", Name, Level);
    CheckString(Info->pConfigFile, Registration->ConfigFile, "configuration file", Name, Level);
    if (Level > 2 && Registration->Dependent[0])
        CheckString(Info->pDependentFiles, Registration->Dependent, "first dependent file", Name, Level);

    for (i = 0; i < ValueCount; i++)
    {
        PCWSTR Got;

        if (Level < Values[i].Level || !Registration->Present[i])
            continue;

        Got = *(PCWSTR const *)((const BYTE *)Info + Values[i].Offset);
        if (!Registration->Value[i][0])
        {
            ok(!Got, "%s, level %lu, %s is %s, expected none\n", wine_dbgstr_w(Name), Level,
               wine_dbgstr_w(Values[i].Value), wine_dbgstr_w(Got));
        }
        else
        {
            ok(Got && !lstrcmpiW(Got, Registration->Value[i]), "%s, level %lu, %s is %s, expected %s\n",
               wine_dbgstr_w(Name), Level, wine_dbgstr_w(Values[i].Value), wine_dbgstr_w(Got),
               wine_dbgstr_w(Registration->Value[i]));
        }
    }
}

START_TEST(PrinterDrivers)
{
    WCHAR Printer[MAX_PATH], DriverName[MAX_PATH];
    REGISTRATION Registrations[_countof(Environments)];
    DWORD cchPrinter = _countof(Printer), cbNeeded, cReturned, i, n, k;
    PRINTER_INFO_2W *PrinterInfo;
    HANDLE hPrinter;
    BYTE *Buffer;
    BOOL Ret;

    ZeroMemory(Registrations, sizeof(Registrations));
    Buffer = HeapAlloc(GetProcessHeap(), 0, 65536);
    if (!Buffer)
    {
        skip("Out of memory\n");
        return;
    }

    if (is_reactos())
    {
        RemoveLeftovers();
        StringCchCopyW(DriverName, _countof(DriverName), TEST_DRIVER);
        for (i = 0; i < _countof(Environments); i++)
            Register(&Registrations[i], i, DriverName);

        if (!AddTestPrinter() || !OpenPrinterW(g_szTestPrinter, &hPrinter, NULL))
        {
            skip("No printer of our own: error %lu\n", GetLastError());
            goto Done;
        }
    }
    else
    {
        if (!GetDefaultPrinterW(Printer, &cchPrinter) || !OpenPrinterW(Printer, &hPrinter, NULL))
        {
            skip("No default printer: error %lu\n", GetLastError());
            goto Done;
        }

        if (!GetPrinterW(hPrinter, 2, Buffer, 65536, &cbNeeded))
        {
            skip("GetPrinterW failed with %lu\n", GetLastError());
            ClosePrinter(hPrinter);
            goto Done;
        }
        PrinterInfo = (PRINTER_INFO_2W *)Buffer;
        StringCchCopyW(DriverName, _countof(DriverName), PrinterInfo->pDriverName);
        for (i = 0; i < _countof(Environments); i++)
            Register(&Registrations[i], i, DriverName);
    }

    for (i = 0; i < _countof(Environments); i++)
    {
        if (!Registrations[i].Registered)
        {
            skip("The driver is not registered for %s\n", wine_dbgstr_w(Environments[i].Name));
            continue;
        }

        for (n = 0; n < _countof(Levels); n++)
        {
            DRIVER_INFO_3W *Info = (DRIVER_INFO_3W *)Buffer;
            DWORD Level = Levels[n], cbFirst = 0;

            SetLastError(0xdeadbeef);
            Ret = GetPrinterDriverW(hPrinter, (PWSTR)Environments[i].Name, Level, NULL, 0, &cbFirst);
            ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER && cbFirst,
               "level %lu: %d, error %lu, %lu bytes\n", Level, Ret, GetLastError(), cbFirst);

            Ret = GetPrinterDriverW(hPrinter, (PWSTR)Environments[i].Name, Level, Buffer, 65536, &cbNeeded);
            ok(Ret, "level %lu: error %lu\n", Level, GetLastError());
            if (!Ret)
                continue;
            CheckString(Info->pName, DriverName, "name", Environments[i].Name, Level);
            CheckDriver(Info, Level, i, &Registrations[i]);

            Ret = EnumPrinterDriversW(NULL, (PWSTR)Environments[i].Name, Level, Buffer, 65536, &cbNeeded, &cReturned);
            ok(Ret, "EnumPrinterDriversW level %lu: error %lu\n", Level, GetLastError());
            if (!Ret)
                continue;

            for (k = 0; k < cReturned; k++)
            {
                SIZE_T Size = Level == 2 ? sizeof(DRIVER_INFO_2W) : Level == 3 ? sizeof(DRIVER_INFO_3W) :
                              Level == 6 ? sizeof(DRIVER_INFO_6W) : sizeof(DRIVER_INFO_8W);
                DRIVER_INFO_3W *Entry = (DRIVER_INFO_3W *)(Buffer + k * Size);

                if (!lstrcmpiW(Entry->pName, DriverName))
                {
                    CheckDriver(Entry, Level, i, &Registrations[i]);
                    break;
                }
            }
            ok(k < cReturned, "level %lu: the driver is not among the %lu of %s\n", Level, cReturned,
               wine_dbgstr_w(Environments[i].Name));
        }

        /* No environment means the one of the caller */
        if (!lstrcmpiW(Environments[i].Name, OWN_ENVIRONMENT))
        {
            Ret = GetPrinterDriverW(hPrinter, NULL, 2, Buffer, 65536, &cbNeeded);
            ok(Ret, "error %lu\n", GetLastError());
            if (Ret)
                CheckDriver((DRIVER_INFO_3W *)Buffer, 2, i, &Registrations[i]);
        }
    }

    /* A registration without a monitor and a data type: they are those of the printer */
    for (i = 0; i < _countof(Environments); i++)
    {
        static const DWORD Size = sizeof(DRIVER_INFO_3W);
        DRIVER_INFO_3W *Info = (DRIVER_INFO_3W *)Buffer;
        HKEY hKey;

        if (!Registrations[i].Created ||
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, Registrations[i].Key, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        {
            continue;
        }
        RegDeleteValueW(hKey, L"Monitor");
        RegDeleteValueW(hKey, L"Datatype");
        RegCloseKey(hKey);

        Ret = GetPrinterDriverW(hPrinter, (PWSTR)Environments[i].Name, 3, Buffer, 65536, &cbNeeded);
        ok(Ret, "%s: error %lu\n", wine_dbgstr_w(Environments[i].Name), GetLastError());
        if (Ret)
        {
            ok(Info->pDefaultDataType && !lstrcmpiW(Info->pDefaultDataType, L"RAW"), "%s: data type %s\n",
               wine_dbgstr_w(Environments[i].Name), wine_dbgstr_w(Info->pDefaultDataType));
            ok(Info->pMonitorName && Info->pMonitorName[0], "%s: monitor %s\n",
               wine_dbgstr_w(Environments[i].Name), wine_dbgstr_w(Info->pMonitorName));
        }

        Ret = EnumPrinterDriversW(NULL, (PWSTR)Environments[i].Name, 3, Buffer, 65536, &cbNeeded, &cReturned);
        ok(Ret, "%s: error %lu\n", wine_dbgstr_w(Environments[i].Name), GetLastError());
        for (k = 0; Ret && k < cReturned; k++)
        {
            Info = (DRIVER_INFO_3W *)(Buffer + k * Size);
            if (lstrcmpiW(Info->pName, DriverName))
                continue;
            ok(Info->pDefaultDataType && !lstrcmpiW(Info->pDefaultDataType, L"RAW"), "%s, listed: data type %s\n",
               wine_dbgstr_w(Environments[i].Name), wine_dbgstr_w(Info->pDefaultDataType));
            ok(Info->pMonitorName && Info->pMonitorName[0], "%s, listed: monitor %s\n",
               wine_dbgstr_w(Environments[i].Name), wine_dbgstr_w(Info->pMonitorName));
            break;
        }
    }

    /* A file named with a path of its own: the driver is answered as one without a registration */
    for (i = 0; i < _countof(Environments); i++)
    {
        static const WCHAR Relative[] = L"apitest\\apitest_driver.dll";
        HKEY hKey;

        if (!Registrations[i].Created ||
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, Registrations[i].Key, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        {
            continue;
        }
        SetString(hKey, L"Driver", REG_SZ, Relative, sizeof(Relative));
        RegCloseKey(hKey);

        Ret = GetPrinterDriverW(hPrinter, (PWSTR)Environments[i].Name, 2, Buffer, 65536, &cbNeeded);
        ok(Ret, "%s: error %lu\n", wine_dbgstr_w(Environments[i].Name), GetLastError());
        if (Ret)
        {
            DRIVER_INFO_2W *Info = (DRIVER_INFO_2W *)Buffer;

            ok(Info->pConfigFile && lstrcmpiW(Info->pConfigFile, Registrations[i].ConfigFile),
               "%s: configuration file %s\n", wine_dbgstr_w(Environments[i].Name), wine_dbgstr_w(Info->pConfigFile));
        }
    }

    /* A driver without a registration still has an answer */
    for (i = 0; i < _countof(Environments); i++)
    {
        BOOL Created = Registrations[i].Created;

        Unregister(&Registrations[i]);
        if (!Created)
            continue;

        Ret = GetPrinterDriverW(hPrinter, (PWSTR)Environments[i].Name, 2, Buffer, 65536, &cbNeeded);
        ok(Ret, "%s without a registration: error %lu\n", wine_dbgstr_w(Environments[i].Name), GetLastError());
        if (Ret)
        {
            DRIVER_INFO_2W *Info = (DRIVER_INFO_2W *)Buffer;

            ok(Info->pConfigFile && lstrcmpiW(Info->pConfigFile, Registrations[i].ConfigFile),
               "%s without a registration: configuration file %s\n", wine_dbgstr_w(Environments[i].Name),
               wine_dbgstr_w(Info->pConfigFile));
        }
    }

    ClosePrinter(hPrinter);

Done:
    if (is_reactos())
        RemoveLeftovers();
    HeapFree(GetProcessHeap(), 0, Buffer);
}
