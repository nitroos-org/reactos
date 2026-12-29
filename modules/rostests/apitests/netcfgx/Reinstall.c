/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Installing the driver of a network card again leaves the card its one connection
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Not measured on Windows, and it installs a driver: ReactOS only. It needs a PCI network card that is installed, and
 * installs its driver again twice, as the device manager does (UpdateDriverForPlugAndPlayDevices) and with setupapi
 * (DIF_INSTALLDEVICE). The connection keeps its identifier, name and address settings, and nothing is added beside it.
 * Neither install stops a card that is running; a new driver is loaded at the next start. The card has to use DHCP and
 * to have an address; the test ends when it has one.
 */

#define COBJMACROS
#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <setupapi.h>
#include <newdev.h>
#include <devguid.h>
#include <shlobj.h>
#include <strsafe.h>

#define NETWORK_KEY     L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}"
#define CLASS_KEY       L"SYSTEM\\CurrentControlSet\\Control\\Class\\"
#define TCPIP_KEY       L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\"
#define TCPIP6_LINKAGE  L"SYSTEM\\CurrentControlSet\\Services\\Tcpip6\\Linkage"
#define TEST_NAME       L"Reinstalled card"
#define TEST_GATEWAY    L"10.0.2.77\0"

typedef BOOL (WINAPI *FN_UPDATE)(HWND, LPCWSTR, LPCWSTR, DWORD, PBOOL);

typedef struct _CARD
{
    WCHAR InstanceId[200];
    WCHAR HardwareId[200];
    WCHAR Inf[MAX_PATH];
    WCHAR Id[64];           /* NetCfgInstanceId */
} CARD;

typedef struct _COUNTS
{
    DWORD Connections;      /* subkeys of the network class key that have a Connection key */
    DWORD Interfaces;       /* subkeys of Tcpip\Parameters\Interfaces */
    DWORD Bind, Export, Route, Bind6, Export6, Route6;
    DWORD Adapters;         /* GetAdaptersInfo */
    DWORD Folder;           /* what the Network Connections folder lists */
} COUNTS;

/* Writes a value, or removes it when Data is NULL */
static LSTATUS
SetValue(PCWSTR Path, PCWSTR Value, DWORD Type, const void *Data, DWORD Size)
{
    LSTATUS Status;
    HKEY Key;

    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_SET_VALUE, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = Data ? RegSetValueExW(Key, Value, 0, Type, Data, Size) : RegDeleteValueW(Key, Value);
    RegCloseKey(Key);
    return Status;
}

/* The number of strings of a REG_MULTI_SZ value */
static DWORD
CountStrings(PCWSTR Key, PCWSTR Value)
{
    static WCHAR Data[4096];
    DWORD Size = sizeof(Data), Type, Count = 0;
    PCWSTR String;

    ZeroMemory(Data, sizeof(Data));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key, Value, RRF_RT_REG_MULTI_SZ, &Type, Data, &Size) != ERROR_SUCCESS)
        return 0;
    for (String = Data; *String; String += wcslen(String) + 1)
        Count++;
    return Count;
}

static DWORD
CountSubKeys(PCWSTR Path, PCWSTR Child)
{
    WCHAR Name[256], Sub[300];
    DWORD Index, Length, Count = 0;
    HKEY Key, Found;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return 0;
    for (Index = 0;; Index++)
    {
        Length = _countof(Name);
        if (RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (Child)
        {
            StringCchPrintfW(Sub, _countof(Sub), L"%s\\%s", Name, Child);
            if (RegOpenKeyExW(Key, Sub, 0, KEY_READ, &Found) != ERROR_SUCCESS)
                continue;
            RegCloseKey(Found);
        }
        Count++;
    }
    RegCloseKey(Key);
    return Count;
}

static DWORD
CountAdapters(PCWSTR Id)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO Adapter = (PIP_ADAPTER_INFO)Buffer;
    ULONG Size = sizeof(Buffer);
    WCHAR Name[MAX_ADAPTER_NAME_LENGTH + 4];
    DWORD Count = 0;
    BOOL Found = FALSE;

    if (GetAdaptersInfo(Adapter, &Size) != ERROR_SUCCESS)
        return 0;
    for (; Adapter; Adapter = Adapter->Next, Count++)
    {
        MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1, Name, _countof(Name));
        if (!_wcsicmp(Name, Id))
            Found = TRUE;
    }
    return Found ? Count : 0;
}

static DWORD
CountFolder(VOID)
{
    /* The Network Connections folder of the shell */
    static const CLSID FolderClass =
        { 0x7007ACC7, 0x3202, 0x11D1, { 0xAA, 0xD2, 0x00, 0x80, 0x5F, 0xC1, 0x27, 0x0E } };
    IShellFolder *Folder;
    IEnumIDList *Enum;
    LPITEMIDLIST Item;
    ULONG Fetched;
    DWORD Count = 0;

    if (FAILED(CoCreateInstance(&FolderClass, NULL, CLSCTX_INPROC_SERVER, &IID_IShellFolder, (void **)&Folder)))
        return 0;
    if (IShellFolder_EnumObjects(Folder, NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &Enum) == S_OK)
    {
        while (IEnumIDList_Next(Enum, 1, &Item, &Fetched) == S_OK && Fetched == 1)
        {
            Count++;
            CoTaskMemFree(Item);
        }
        IEnumIDList_Release(Enum);
    }
    IShellFolder_Release(Folder);
    return Count;
}

static VOID
Count(const CARD *Card, COUNTS *Counts)
{
    Counts->Folder = CountFolder();
    Counts->Connections = CountSubKeys(NETWORK_KEY, L"Connection");
    Counts->Interfaces = CountSubKeys(TCPIP_KEY L"Parameters\\Interfaces", NULL);
    Counts->Bind = CountStrings(TCPIP_KEY L"Linkage", L"Bind");
    Counts->Export = CountStrings(TCPIP_KEY L"Linkage", L"Export");
    Counts->Route = CountStrings(TCPIP_KEY L"Linkage", L"Route");
    Counts->Bind6 = CountStrings(TCPIP6_LINKAGE, L"Bind");
    Counts->Export6 = CountStrings(TCPIP6_LINKAGE, L"Export");
    Counts->Route6 = CountStrings(TCPIP6_LINKAGE, L"Route");
    Counts->Adapters = CountAdapters(Card->Id);
}

/* The first present PCI network card that has a connection */
/* The present network devices that have HardwareId among their hardware IDs */
static DWORD
CountCards(PCWSTR HardwareId)
{
    SP_DEVINFO_DATA Data = { sizeof(Data) };
    static WCHAR Ids[2048];
    HDEVINFO Set;
    DWORD Index, Cards = 0;
    PCWSTR Id;

    Set = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, NULL, NULL, DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return 0;
    for (Index = 0; SetupDiEnumDeviceInfo(Set, Index, &Data); Index++)
    {
        ZeroMemory(Ids, sizeof(Ids));
        if (!SetupDiGetDeviceRegistryPropertyW(Set, &Data, SPDRP_HARDWAREID, NULL, (PBYTE)Ids,
                                               sizeof(Ids) - 2 * sizeof(WCHAR), NULL))
        {
            continue;
        }
        for (Id = Ids; *Id; Id += wcslen(Id) + 1)
        {
            if (!_wcsicmp(Id, HardwareId))
            {
                Cards++;
                break;
            }
        }
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Cards;
}

static BOOL
FindCard(CARD *Card)
{
    SP_DEVINFO_DATA Data = { sizeof(Data) };
    WCHAR Driver[128], Path[300], Inf[64];
    HDEVINFO Set;
    DWORD Index, Size;
    BOOL Found = FALSE;

    Set = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, L"PCI", NULL, DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return FALSE;
    for (Index = 0; !Found && SetupDiEnumDeviceInfo(Set, Index, &Data); Index++)
    {
        if (!SetupDiGetDeviceRegistryPropertyW(Set, &Data, SPDRP_DRIVER, NULL, (PBYTE)Driver, sizeof(Driver), NULL) ||
            !SetupDiGetDeviceRegistryPropertyW(Set, &Data, SPDRP_HARDWAREID, NULL, (PBYTE)Card->HardwareId,
                                               sizeof(Card->HardwareId), NULL) ||
            !SetupDiGetDeviceInstanceIdW(Set, &Data, Card->InstanceId, _countof(Card->InstanceId), NULL))
        {
            continue;
        }
        StringCchPrintfW(Path, _countof(Path), CLASS_KEY L"%s", Driver);
        Size = sizeof(Card->Id);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"NetCfgInstanceId", RRF_RT_REG_SZ, NULL, Card->Id, &Size))
            continue;
        Size = sizeof(Inf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"InfPath", RRF_RT_REG_SZ, NULL, Inf, &Size))
            continue;
        GetWindowsDirectoryW(Card->Inf, _countof(Card->Inf));
        StringCchCatW(Card->Inf, _countof(Card->Inf), L"\\inf\\");
        StringCchCatW(Card->Inf, _countof(Card->Inf), Inf);
        Found = TRUE;
    }
    SetupDiDestroyDeviceInfoList(Set);
    return Found;
}

/* The DIF_INSTALLDEVICE of the card with the driver of its INF */
static BOOL
InstallWithSetupApi(const CARD *Card)
{
    SP_DEVINFO_DATA Data = { sizeof(Data) };
    SP_DEVINSTALL_PARAMS_W Params = { sizeof(Params) };
    SP_DRVINFO_DATA_W Driver = { sizeof(Driver) };
    HDEVINFO Set;
    BOOL Ret = FALSE;
    DWORD Error;

    Set = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_NET, NULL);
    if (Set == INVALID_HANDLE_VALUE)
        return FALSE;
    if (SetupDiOpenDeviceInfoW(Set, Card->InstanceId, NULL, 0, &Data) &&
        SetupDiGetDeviceInstallParamsW(Set, &Data, &Params))
    {
        Params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
        StringCchCopyW(Params.DriverPath, _countof(Params.DriverPath), Card->Inf);
        Ret = SetupDiSetDeviceInstallParamsW(Set, &Data, &Params) &&
              SetupDiBuildDriverInfoList(Set, &Data, SPDIT_COMPATDRIVER) &&
              SetupDiEnumDriverInfoW(Set, &Data, SPDIT_COMPATDRIVER, 0, &Driver) &&
              SetupDiSetSelectedDriverW(Set, &Data, &Driver) &&
              SetupDiCallClassInstaller(DIF_INSTALLDEVICE, Set, &Data);
    }
    Error = GetLastError();
    SetupDiDestroyDeviceInfoList(Set);
    SetLastError(Error);
    return Ret;
}

static VOID
Check(PCSTR Route, const CARD *Card, const COUNTS *Before)
{
    CARD Now;
    COUNTS After;
    WCHAR Path[300], Name[128];
    DWORD Size, Retry, Value, ValueSize = sizeof(Value);

    /* the card keeps running; a short wait in case it is not listed at once */
    for (Retry = 0; Retry < 50 && CountAdapters(Card->Id) != Before->Adapters; Retry++)
        Sleep(100);

    ok(FindCard(&Now), "%s: the card is gone\n", Route);
    ok(!_wcsicmp(Now.Id, Card->Id), "%s: the card's connection is %ls, was %ls\n", Route, Now.Id, Card->Id);

    Count(Card, &After);
#define SAME(Field) ok(After.Field == Before->Field, "%s: " #Field " %lu, was %lu\n", Route, After.Field, Before->Field)
    SAME(Connections);
    SAME(Interfaces);
    SAME(Bind);
    SAME(Export);
    SAME(Route);
    SAME(Bind6);
    SAME(Export6);
    SAME(Route6);
    SAME(Adapters);
    SAME(Folder);
#undef SAME

    Size = sizeof(Name);
    Name[0] = 0;
    StringCchPrintfW(Path, _countof(Path), NETWORK_KEY L"\\%s\\Connection", Card->Id);
    RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"Name", RRF_RT_REG_SZ, NULL, Name, &Size);
    ok(!wcscmp(Name, TEST_NAME), "%s: the connection is named '%ls'\n", Route, Name);

    StringCchPrintfW(Path, _countof(Path), TCPIP_KEY L"Parameters\\Interfaces\\%s", Card->Id);
    Size = sizeof(Name);
    Name[0] = 0;
    RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"DefaultGateway", RRF_RT_REG_MULTI_SZ, NULL, Name, &Size);
    ok(!wcscmp(Name, TEST_GATEWAY), "%s: DefaultGateway is '%ls'\n", Route, Name);
    Value = 0;
    RegGetValueW(HKEY_LOCAL_MACHINE, Path, L"EnableDHCP", RRF_RT_REG_DWORD, NULL, &Value, &ValueSize);
    ok(Value == 1, "%s: EnableDHCP %lu\n", Route, Value);
}

/* A value as it is stored */
static LSTATUS
ReadValue(PCWSTR Path, PCWSTR Value, DWORD *Type, void *Data, DWORD *Size)
{
    LSTATUS Status;
    HKEY Key;

    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = RegQueryValueExW(Key, Value, NULL, Type, Data, Size);
    RegCloseKey(Key);
    return Status;
}

static BOOL
HasAddress(PCWSTR Id)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO Adapter = (PIP_ADAPTER_INFO)Buffer;
    ULONG Size = sizeof(Buffer);
    WCHAR Name[MAX_ADAPTER_NAME_LENGTH + 4];

    if (GetAdaptersInfo(Adapter, &Size) != ERROR_SUCCESS)
        return FALSE;
    for (; Adapter; Adapter = Adapter->Next)
    {
        MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1, Name, _countof(Name));
        if (!_wcsicmp(Name, Id))
        {
            return Adapter->IpAddressList.IpAddress.String[0] &&
                   strcmp(Adapter->IpAddressList.IpAddress.String, "0.0.0.0");
        }
    }
    return FALSE;
}

static BOOL
WaitForAddress(PCWSTR Id, DWORD Seconds)
{
    DWORD Retry;

    for (Retry = 0; Retry < Seconds * 10 && !HasAddress(Id); Retry++)
        Sleep(100);
    return HasAddress(Id);
}

static VOID
RestartCard(const CARD *Card)
{
    SP_DEVINFO_DATA Data = { sizeof(Data) };
    SP_PROPCHANGE_PARAMS Change = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE },
                                    DICS_PROPCHANGE, DICS_FLAG_GLOBAL, 0 };
    HDEVINFO Set;

    Set = SetupDiCreateDeviceInfoList(&GUID_DEVCLASS_NET, NULL);
    if (Set == INVALID_HANDLE_VALUE)
        return;
    if (SetupDiOpenDeviceInfoW(Set, Card->InstanceId, NULL, 0, &Data) &&
        SetupDiSetClassInstallParamsW(Set, &Data, &Change.ClassInstallHeader, sizeof(Change)))
    {
        SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, Set, &Data);
    }
    SetupDiDestroyDeviceInfoList(Set);
}

START_TEST(Reinstall)
{
    static const WCHAR Gateway[] = TEST_GATEWAY;
    static BYTE OldName[1024], OldGateway[4096];
    DWORD NameSize = sizeof(OldName), GatewaySize = sizeof(OldGateway), NameType, GatewayType = 0;
    DWORD Dhcp = 0, DhcpSize = sizeof(Dhcp);
    WCHAR NamePath[300], InterfacePath[300];
    LSTATUS HadGateway, Status;
    FN_UPDATE pUpdate;
    BOOL Ret, Reboot;
    HMODULE NewDev;
    HRESULT ComResult;
    CARD Card;
    COUNTS Before;

    if (!is_reactos())
    {
        skip("Installs a driver again: not measured on Windows\n");
        return;
    }
    if (!FindCard(&Card))
    {
        skip("No PCI network card with a connection\n");
        return;
    }

    StringCchPrintfW(NamePath, _countof(NamePath), NETWORK_KEY L"\\%s\\Connection", Card.Id);
    StringCchPrintfW(InterfacePath, _countof(InterfacePath), TCPIP_KEY L"Parameters\\Interfaces\\%s", Card.Id);
    /* UpdateDriverForPlugAndPlayDevices installs every card with the hardware ID, and only this one is looked at */
    if (CountCards(Card.HardwareId) != 1)
    {
        skip("More than one card with the hardware ID %ls\n", Card.HardwareId);
        return;
    }
    /* with a static address the card would have the test gateway as its route when it next starts */
    if (RegGetValueW(HKEY_LOCAL_MACHINE, InterfacePath, L"EnableDHCP", RRF_RT_REG_DWORD, NULL, &Dhcp,
                     &DhcpSize) != ERROR_SUCCESS || Dhcp != 1)
    {
        skip("The card does not use DHCP\n");
        return;
    }
    /* nothing is changed unless it can be put back */
    if (ReadValue(NamePath, L"Name", &NameType, OldName, &NameSize) != ERROR_SUCCESS)
    {
        skip("Cannot read the name of the card's connection\n");
        return;
    }
    HadGateway = ReadValue(InterfacePath, L"DefaultGateway", &GatewayType, OldGateway, &GatewaySize);
    if (HadGateway != ERROR_SUCCESS && HadGateway != ERROR_FILE_NOT_FOUND)
    {
        skip("Cannot read the card's DefaultGateway: %ld\n", HadGateway);
        return;
    }
    /* nothing is installed while the card is still getting its address */
    if (!WaitForAddress(Card.Id, 10))
    {
        skip("The card has no address\n");
        return;
    }
    if (SetValue(NamePath, L"Name", REG_SZ, TEST_NAME, sizeof(TEST_NAME)) != ERROR_SUCCESS)
    {
        skip("Cannot change the connection (not elevated?)\n");
        return;
    }
    if (SetValue(InterfacePath, L"DefaultGateway", REG_MULTI_SZ, Gateway, sizeof(Gateway)) != ERROR_SUCCESS)
    {
        SetValue(NamePath, L"Name", NameType, OldName, NameSize);
        skip("Cannot change the card's DefaultGateway\n");
        return;
    }
    ComResult = CoInitialize(NULL);
    Count(&Card, &Before);
    trace("card %ls, connection %ls: %lu connections, %lu interfaces, %lu adapters, %lu in the folder, %lu bindings\n",
          Card.HardwareId, Card.Id, Before.Connections, Before.Interfaces, Before.Adapters, Before.Folder, Before.Bind);

    NewDev = LoadLibraryW(L"newdev.dll");
    pUpdate = (FN_UPDATE)GetProcAddress(NewDev, "UpdateDriverForPlugAndPlayDevicesW");
    ok(pUpdate != NULL, "No UpdateDriverForPlugAndPlayDevicesW\n");
    if (pUpdate)
    {
        Ret = pUpdate(NULL, Card.HardwareId, Card.Inf, INSTALLFLAG_FORCE | INSTALLFLAG_NONINTERACTIVE, &Reboot);
        ok(Ret, "UpdateDriverForPlugAndPlayDevices failed: %lu\n", GetLastError());
        Check("update driver", &Card, &Before);
    }

    Ret = InstallWithSetupApi(&Card);
    ok(Ret, "DIF_INSTALLDEVICE failed: %lu\n", GetLastError());
    Check("setupapi", &Card, &Before);

    /* put back what was changed; on a card that got another connection this is the old one */
    Status = SetValue(NamePath, L"Name", NameType, OldName, NameSize);
    ok(Status == ERROR_SUCCESS, "Cannot put the name back: %ld\n", Status);
    Status = SetValue(InterfacePath, L"DefaultGateway", GatewayType,
                      HadGateway == ERROR_SUCCESS ? OldGateway : NULL, GatewaySize);
    ok(Status == ERROR_SUCCESS, "Cannot put DefaultGateway back: %ld\n", Status);

    /* what runs next finds the card with an address */
    if (!WaitForAddress(Card.Id, 20))
    {
        RestartCard(&Card);
        ok(WaitForAddress(Card.Id, 15), "The card has no address\n");
    }

    FreeLibrary(NewDev);
    if (SUCCEEDED(ComResult))
        CoUninitialize();
}
