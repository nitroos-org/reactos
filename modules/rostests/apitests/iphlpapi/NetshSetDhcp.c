/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ip set address source=dhcp on an interface that has a fixed address and a default
 *              gateway: the fixed default route goes, the default route through the gateway of the DHCP server
 *              appears, and the gateway lists in the registry are empty. With a gateway of its own, with the one
 *              the DHCP server names, and without a gateway (no default route then, not one of 0.0.0.0). And another
 *              fixed address with gateway=none on an interface that has a gateway: no default route, empty lists.
 *              Only exit codes, the address and route tables and the registry are looked at. The adapter is given
 *              back to DHCP at the end; a fixed default route or gateway that is still there then is removed, so
 *              that a failure does not spill into later tests.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <stdio.h>

#define OWN_GATEWAY 0xfe4da8c0  /* 192.168.77.254 */

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index;
static ULONG DhcpAddress, DhcpMask, DhcpGateway;

/* Runs netsh and returns its exit code, -1 when it did not run or did not end. A netsh that is still running is not
   stopped: stopped half way it would leave the adapter half configured */
static LONG Netsh(PCWSTR Arguments)
{
    WCHAR Line[768];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Code = (DWORD)-1;

    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface ip set address name=\"%s\" %s", Name, Arguments);
    Line[ARRAYSIZE(Line) - 1] = 0;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return -1;
    if (WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (LONG)Code;
}

/* The default routes of the interface through a gateway (0: through any gateway) */
static ULONG DefaultRoutes(ULONG Gateway)
{
    MIB_IPFORWARDTABLE *Table;
    ULONG Size = 0, i, Count = 0;

    GetIpForwardTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpForwardTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
        {
            MIB_IPFORWARDROW *Row = &Table->table[i];

            if (Row->dwForwardDest == 0 && Row->dwForwardMask == 0 && Row->dwForwardIfIndex == Index &&
                (!Gateway || Row->dwForwardNextHop == Gateway))
                Count++;
        }
    }
    free(Table);
    return Count;
}

static BOOL HasAddress(ULONG Address)
{
    MIB_IPADDRTABLE *Table;
    ULONG Size = 0, i;
    BOOL Found = FALSE;

    GetIpAddrTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpAddrTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
            if (Table->table[i].dwAddr == Address && Table->table[i].dwIndex == Index)
                Found = TRUE;
    }
    free(Table);
    return Found;
}

/* Whether the DefaultGateway value of the interface lists a gateway */
static BOOL RegistryHasGateway(void)
{
    WCHAR Value[256] = {0};
    DWORD Size = sizeof(Value) - 2 * sizeof(WCHAR);
    HKEY Key;
    BOOL Found = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(Key, L"DefaultGateway", NULL, NULL, (PBYTE)Value, &Size) == ERROR_SUCCESS)
        Found = Value[0] != 0;
    RegCloseKey(Key);
    return Found;
}

/* Whether DefaultGateway and DefaultGatewayMetric both hold a list of nothing, of one character */
static BOOL RegistryListsEmpty(void)
{
    static const WCHAR *const Names[] = { L"DefaultGateway", L"DefaultGatewayMetric" };
    HKEY Key;
    ULONG i, Empty = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; i < ARRAYSIZE(Names); i++)
    {
        WCHAR Value[4] = { 0xffff };
        DWORD Size = sizeof(Value), Type;

        if (RegQueryValueExW(Key, Names[i], NULL, &Type, (PBYTE)Value, &Size) == ERROR_SUCCESS &&
            Type == REG_MULTI_SZ && Size == sizeof(WCHAR) && Value[0] == 0)
            Empty++;
    }
    RegCloseKey(Key);
    return Empty == ARRAYSIZE(Names);
}

static BOOL IsOnDhcp(void)
{
    return HasAddress(DhcpAddress) && DefaultRoutes(DhcpGateway) == 1 && DefaultRoutes(0) == 1;
}

static BOOL Wait(BOOL (*Condition)(void), ULONG Milliseconds)
{
    ULONG Start = GetTickCount();

    while (!Condition())
    {
        if (GetTickCount() - Start >= Milliseconds)
            return FALSE;
        Sleep(200);
    }
    return TRUE;
}

static ULONG FixedAddress, FixedGateway;

static BOOL IsFixed(void)
{
    return HasAddress(FixedAddress) && DefaultRoutes(FixedGateway) == 1;
}

/* A fixed address with a gateway */
static BOOL SetFixed(const char *Case, ULONG Address, ULONG Mask, ULONG Gateway)
{
    WCHAR Arguments[256];
    char AddressA[16], MaskA[16], GatewayA[16];
    struct in_addr In;
    LONG Code;

    FixedAddress = Address;
    FixedGateway = Gateway;
    In.s_addr = Address;
    strcpy(AddressA, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskA, inet_ntoa(In));
    In.s_addr = Gateway;
    strcpy(GatewayA, inet_ntoa(In));

    _snwprintf(Arguments, ARRAYSIZE(Arguments), L"source=static addr=%S mask=%S gateway=%S gwmetric=1",
               AddressA, MaskA, GatewayA);
    Code = Netsh(Arguments);
    ok(Code == 0, "%s: set address static: %ld\n", Case, Code);
    if (!Wait(IsFixed, 5000))
    {
        ok(FALSE, "%s: the fixed address and its default route are not there\n", Case);
        return FALSE;
    }
    ok(RegistryHasGateway(), "%s: the fixed gateway is not in the registry\n", Case);
    return TRUE;
}

static BOOL Switch(const char *Case, ULONG Address, ULONG Mask, ULONG Gateway)
{
    LONG Code;

    if (!SetFixed(Case, Address, Mask, Gateway))
        return FALSE;

    Code = Netsh(L"source=dhcp");
    ok(Code == 0, "%s: set address dhcp: %ld\n", Case, Code);
    ok(Wait(IsOnDhcp, 12000), "%s: not back on DHCP: address %d, default routes via the DHCP gateway %lu, in all %lu\n",
       Case, HasAddress(DhcpAddress), DefaultRoutes(DhcpGateway), DefaultRoutes(0));
    if (Gateway != DhcpGateway)
        ok(DefaultRoutes(Gateway) == 0, "%s: the fixed default route is still there\n", Case);
    ok(RegistryListsEmpty(), "%s: the gateway lists in the registry are not empty\n", Case);
    return TRUE;
}

/* A fixed address without a gateway: no default route at all, not one of 0.0.0.0 */
static BOOL SwitchWithoutGateway(ULONG Address, ULONG Mask)
{
    WCHAR Arguments[256];
    char AddressA[16], MaskA[16];
    struct in_addr In;
    ULONG Start;
    LONG Code;

    In.s_addr = Address;
    strcpy(AddressA, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskA, inet_ntoa(In));
    _snwprintf(Arguments, ARRAYSIZE(Arguments), L"source=static addr=%S mask=%S", AddressA, MaskA);
    Code = Netsh(Arguments);
    ok(Code == 0, "no gateway: set address static: %ld\n", Code);
    for (Start = GetTickCount(); !HasAddress(Address) && GetTickCount() - Start < 5000; )
        Sleep(200);
    if (!HasAddress(Address))
    {
        ok(FALSE, "no gateway: the fixed address is not there\n");
        return FALSE;
    }
    ok(DefaultRoutes(0) == 0, "no gateway: %lu default routes\n", DefaultRoutes(0));
    ok(RegistryListsEmpty(), "no gateway: the gateway lists in the registry are not empty\n");

    Code = Netsh(L"source=dhcp");
    ok(Code == 0, "no gateway: set address dhcp: %ld\n", Code);
    ok(Wait(IsOnDhcp, 12000), "no gateway: not back on DHCP: address %d, default routes via the DHCP gateway %lu\n",
       HasAddress(DhcpAddress), DefaultRoutes(DhcpGateway));
    ok(RegistryListsEmpty(), "no gateway: the gateway lists are not empty on DHCP\n");
    return TRUE;
}

/* A fixed address with a gateway, then another address with gateway=none: the gateway goes */
static BOOL GatewayNone(const char *Case, ULONG Address, ULONG NewAddress, ULONG Mask, ULONG Gateway)
{
    WCHAR Arguments[256];
    char AddressA[16], MaskA[16];
    struct in_addr In;
    ULONG Start;
    LONG Code;

    if (!SetFixed(Case, Address, Mask, Gateway))
        return FALSE;

    In.s_addr = NewAddress;
    strcpy(AddressA, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskA, inet_ntoa(In));
    _snwprintf(Arguments, ARRAYSIZE(Arguments), L"source=static addr=%S mask=%S gateway=none", AddressA, MaskA);
    Code = Netsh(Arguments);
    ok(Code == 0, "%s: set address with gateway=none: %ld\n", Case, Code);
    for (Start = GetTickCount();
         (!HasAddress(NewAddress) || DefaultRoutes(0)) && GetTickCount() - Start < 5000; )
        Sleep(200);
    ok(HasAddress(NewAddress), "%s: the new address is not there\n", Case);
    ok(!HasAddress(Address), "%s: the old address is still there\n", Case);
    ok(DefaultRoutes(0) == 0, "%s: %lu default routes\n", Case, DefaultRoutes(0));
    ok(RegistryListsEmpty(), "%s: the gateway lists in the registry are not empty\n", Case);

    Code = Netsh(L"source=dhcp");
    ok(Code == 0, "%s: set address dhcp: %ld\n", Case, Code);
    ok(Wait(IsOnDhcp, 12000), "%s: not back on DHCP: address %d, default routes via the DHCP gateway %lu\n",
       Case, HasAddress(DhcpAddress), DefaultRoutes(DhcpGateway));
    return TRUE;
}

/* The first adapter that takes its address from DHCP and has a gateway */
static BOOL FindAdapter(void)
{
    PIP_ADAPTER_INFO Adapters, A;
    ULONG Size = 0;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Adapters = malloc(Size);
    if (!Adapters || GetAdaptersInfo(Adapters, &Size) != NO_ERROR)
    {
        free(Adapters);
        return FALSE;
    }
    for (A = Adapters; A; A = A->Next)
    {
        ULONG Address = inet_addr(A->IpAddressList.IpAddress.String);
        ULONG Gateway = inet_addr(A->GatewayList.IpAddress.String);
        WCHAR Guid[64];

        if (!A->DhcpEnabled || !Address || (ntohl(Address) >> 16) == 0xa9fe || !Gateway || Gateway == INADDR_NONE)
            continue;
        Index = A->Index;
        DhcpAddress = Address;
        DhcpMask = inet_addr(A->IpAddressList.IpMask.String);
        DhcpGateway = Gateway;
        MultiByteToWideChar(CP_ACP, 0, A->AdapterName, -1, Guid, ARRAYSIZE(Guid));
        _snwprintf(KeyName, ARRAYSIZE(KeyName), L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%s",
                   Guid);
        /* the name netsh knows the interface by */
        {
            PIP_ADAPTER_ADDRESSES All, B;
            ULONG Length = 0;
            ULONG Flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;

            GetAdaptersAddresses(AF_INET, Flags, NULL, NULL, &Length);
            All = malloc(Length);
            if (All && GetAdaptersAddresses(AF_INET, Flags, NULL, All, &Length) == NO_ERROR)
                for (B = All; B; B = B->Next)
                    if (B->IfIndex == Index)
                        wcsncpy(Name, B->FriendlyName, ARRAYSIZE(Name) - 1);
            free(All);
        }
        break;
    }
    free(Adapters);
    return Name[0] != 0;
}

/* What a failed switch may leave behind */
static void CleanUp(void)
{
    MIB_IPFORWARDROW Row;
    HKEY Key;

    if (!IsOnDhcp())
        Netsh(L"source=dhcp");
    if (!Wait(IsOnDhcp, 8000))
        Netsh(L"source=dhcp");
    memset(&Row, 0, sizeof(Row));
    Row.dwForwardIfIndex = Index;
    Row.dwForwardNextHop = OWN_GATEWAY;
    if (DefaultRoutes(OWN_GATEWAY))
        DeleteIpForwardEntry(&Row);
    if (RegistryHasGateway() && RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, L"DefaultGateway", 0, REG_MULTI_SZ, (const BYTE *)L"", sizeof(WCHAR));
        RegSetValueExW(Key, L"DefaultGatewayMetric", 0, REG_MULTI_SZ, (const BYTE *)L"", sizeof(WCHAR));
        RegCloseKey(Key);
    }
    if (!Wait(IsOnDhcp, 8000))
    {
        ok(FALSE, "the adapter is not as it was\n");
        if (!DefaultRoutes(DhcpGateway))
        {
            memset(&Row, 0, sizeof(Row));
            Row.dwForwardIfIndex = Index;
            Row.dwForwardNextHop = DhcpGateway;
            CreateIpForwardEntry(&Row);
        }
    }
}

START_TEST(NetshSetDhcp)
{
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    if (!IsOnDhcp())
    {
        skip("the adapter does not have the one default route of its DHCP lease\n");
        return;
    }

    /* the gateway the DHCP server names, typed in as the fixed one */
    if (Switch("gateway of the server", DhcpAddress ^ htonl(0x40), DhcpMask, DhcpGateway))
    {
        /* no gateway, then a gateway of its own */
        if (!Wait(IsOnDhcp, 1000))
            skip("the adapter is not back on DHCP\n");
        else if (SwitchWithoutGateway(DhcpAddress ^ htonl(0x40), DhcpMask))
        {
            if (Wait(IsOnDhcp, 1000))
                Switch("own gateway", htonl(0xc0a84d01) /* 192.168.77.1 */, htonl(0xffffff00), OWN_GATEWAY);
            else
                skip("the adapter is not back on DHCP\n");
        }
    }

    /* gateway=none, from the gateway of the server and from a gateway of its own */
    if (Wait(IsOnDhcp, 1000) &&
        GatewayNone("none, gateway of the server", DhcpAddress ^ htonl(0x40), DhcpAddress ^ htonl(0x41),
                    DhcpMask, DhcpGateway) &&
        Wait(IsOnDhcp, 1000))
    {
        GatewayNone("none, own gateway", htonl(0xc0a84d01) /* 192.168.77.1 */, htonl(0xc0a84d02),
                    htonl(0xffffff00), OWN_GATEWAY);
    }

    CleanUp();
}
