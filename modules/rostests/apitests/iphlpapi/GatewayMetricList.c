/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The metric of the default gateway is the first entry of the DefaultGatewayMetric list, however long the
 *              list is. netsh sets the own address as a fixed one, the list is written with two and then with ten
 *              entries, and the adapter is restarted each time so that the settings are read again. At the end the
 *              interface is put back on DHCP.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdio.h>

/* Every wait ends at a limit counted from the start: the cases at STEPS_LIMIT ms, the way back at END_LIMIT ms */
#define STEPS_LIMIT 40000
#define END_LIMIT   55000

static DWORD StartTime, Limit = STEPS_LIMIT;

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index, Address, Mask, Gateway;

/* The milliseconds left before the limit */
static ULONG TimeLeft(void)
{
    ULONG Elapsed = GetTickCount() - StartTime;

    return Elapsed >= Limit ? 0 : Limit - Elapsed;
}

/* Runs a command. FALSE when it did not start, did not end before the limit or failed; a command that is still running
   is not stopped, stopped half way it would leave the adapter half configured */
static BOOL Run(PWSTR Line)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Code = 1;

    if (!TimeLeft())
        return FALSE;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        trace("%S: not started, error %lu\n", Line, GetLastError());
        return FALSE;
    }
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, TimeLeft()) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hProcess);
    trace("%S: exit code %lu after %lu ms from the start\n", Line, Code, GetTickCount() - StartTime);
    return Code == 0;
}

static BOOL SetAdmin(const WCHAR *State)
{
    WCHAR Line[768];

    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface set interface name=\"%s\" admin=%s", Name, State);
    Line[ARRAYSIZE(Line) - 1] = 0;
    return Run(Line);
}

/* The default route of the interface; FALSE when it has none */
static BOOL GetDefaultRoute(PMIB_IPFORWARDROW Row)
{
    static BYTE Buffer[32768];
    PMIB_IPFORWARDTABLE Table = (PMIB_IPFORWARDTABLE)Buffer;
    ULONG Size = sizeof(Buffer), i;

    if (GetIpForwardTable(Table, &Size, FALSE) != NO_ERROR)
        return FALSE;
    for (i = 0; i < Table->dwNumEntries; i++)
    {
        if (Table->table[i].dwForwardIfIndex == Index && Table->table[i].dwForwardDest == 0 &&
            Table->table[i].dwForwardMask == 0)
        {
            *Row = Table->table[i];
            return TRUE;
        }
    }
    return FALSE;
}

/* The default route with this gateway, waiting for it until the limit */
static BOOL WaitDefaultRoute(PMIB_IPFORWARDROW Row)
{
    while (!GetDefaultRoute(Row) || Row->dwForwardNextHop != Gateway)
    {
        if (!TimeLeft())
            return FALSE;
        Sleep(200);
    }
    return TRUE;
}

/* Writes a metric list of Count entries, the first one First and the rest 1, and restarts the adapter */
static void TestList(ULONG Count, WCHAR First)
{
    WCHAR List[64];
    MIB_IPFORWARDROW Row;
    ULONG i;
    LONG Error;
    HKEY Key;

    for (i = 0; i < Count; i++)
    {
        List[2 * i] = i ? L'1' : First;
        List[2 * i + 1] = 0;
    }
    List[2 * Count] = 0;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, L"DefaultGatewayMetric", 0, REG_MULTI_SZ, (const BYTE *)List,
                               (2 * Count + 1) * sizeof(WCHAR));
        RegCloseKey(Key);
    }
    ok(Error == ERROR_SUCCESS, "%lu entries: the list was not written, error %ld\n", Count, Error);

    if (!SetAdmin(L"disabled") || !SetAdmin(L"enabled"))
    {
        skip("%lu entries: the adapter was not restarted in time\n", Count);
        return;
    }
    if (!WaitDefaultRoute(&Row))
    {
        ok(FALSE, "%lu entries: no default route after the restart\n", Count);
        return;
    }
    ok(Row.dwForwardMetric1 == (DWORD)(First - L'0'), "%lu entries: metric %lu, expected %lu\n", Count,
       Row.dwForwardMetric1, (DWORD)(First - L'0'));
}

/* The settings of DHCP, without a stored gateway (as on a machine that was never set by hand) */
static void WriteDhcpToRegistry(void)
{
    static const WCHAR Unset[] = L"0.0.0.0\0";
    DWORD Enable = 1;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    RegSetValueExW(Key, L"EnableDHCP", 0, REG_DWORD, (const BYTE *)&Enable, sizeof(Enable));
    RegSetValueExW(Key, L"IPAddress", 0, REG_MULTI_SZ, (const BYTE *)Unset, sizeof(Unset));
    RegSetValueExW(Key, L"SubnetMask", 0, REG_MULTI_SZ, (const BYTE *)Unset, sizeof(Unset));
    RegDeleteValueW(Key, L"DefaultGateway");
    RegDeleteValueW(Key, L"DefaultGatewayMetric");
    RegCloseKey(Key);
}

static BOOL IsDhcp(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    ULONG Size = sizeof(Buffer);

    if (GetAdaptersInfo((PIP_ADAPTER_INFO)Buffer, &Size) != NO_ERROR)
        return FALSE;
    for (A = (PIP_ADAPTER_INFO)Buffer; A && A->Index != Index; A = A->Next)
        ;
    return A && A->DhcpEnabled;
}

/* The first adapter that takes its address from DHCP and has a gateway */
static BOOL FindAdapter(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    PIP_ADAPTER_ADDRESSES B;
    ULONG Size = sizeof(Buffer);
    WCHAR Guid[64];

    if (GetAdaptersInfo((PIP_ADAPTER_INFO)Buffer, &Size) != NO_ERROR)
        return FALSE;
    for (A = (PIP_ADAPTER_INFO)Buffer; A; A = A->Next)
    {
        Address = inet_addr(A->IpAddressList.IpAddress.String);
        Mask = inet_addr(A->IpAddressList.IpMask.String);
        Gateway = inet_addr(A->GatewayList.IpAddress.String);
        if (A->DhcpEnabled && Address && (ntohl(Address) >> 16) != 0xa9fe && Gateway && Gateway != INADDR_NONE)
            break;
    }
    if (!A)
        return FALSE;
    Index = A->Index;
    MultiByteToWideChar(CP_ACP, 0, A->AdapterName, -1, Guid, ARRAYSIZE(Guid));
    _snwprintf(KeyName, ARRAYSIZE(KeyName), L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%s",
               Guid);

    /* the name netsh knows the interface by */
    Size = sizeof(Buffer);
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_DNS_SERVER, NULL, (PIP_ADAPTER_ADDRESSES)Buffer,
                             &Size) != NO_ERROR)
        return FALSE;
    for (B = (PIP_ADAPTER_ADDRESSES)Buffer; B; B = B->Next)
        if (B->IfIndex == Index)
            wcsncpy(Name, B->FriendlyName, ARRAYSIZE(Name) - 1);
    return Name[0] != 0;
}

START_TEST(GatewayMetricList)
{
    WCHAR Line[768];
    char AddressText[16], MaskText[16], GatewayText[16];
    struct in_addr In;
    MIB_IPFORWARDROW Row;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    In.s_addr = Address;
    strcpy(AddressText, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskText, inet_ntoa(In));
    In.s_addr = Gateway;
    strcpy(GatewayText, inet_ntoa(In));

    _snwprintf(Line, ARRAYSIZE(Line),
               L"netsh.exe interface ip set address name=\"%s\" source=static addr=%S mask=%S gateway=%S gwmetric=1",
               Name, AddressText, MaskText, GatewayText);
    Line[ARRAYSIZE(Line) - 1] = 0;
    if (Run(Line))
    {
        TestList(2, L'7');
        TestList(10, L'6');
    }
    else
    {
        ok(FALSE, "netsh did not set the fixed address\n");
    }

    /* the way back: DHCP without the stored gateway written to the registry, and a restart of the adapter, which
       reads it, so that only the route of the lease is there */
    Limit = END_LIMIT;
    SetAdmin(L"enabled");
    WriteDhcpToRegistry();
    ok(SetAdmin(L"disabled") && SetAdmin(L"enabled"), "the adapter was not restarted\n");
    if (!WaitDefaultRoute(&Row))
        ok(FALSE, "no default route with DHCP again\n");
    else
        ok(Row.dwForwardMetric1 != 6 && Row.dwForwardMetric1 != 7, "the fixed metric %lu is left\n",
           Row.dwForwardMetric1);
    ok(IsDhcp(), "the adapter is not on DHCP again\n");
}
