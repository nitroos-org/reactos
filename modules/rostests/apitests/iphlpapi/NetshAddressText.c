/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ip refuses an address or a gateway metric with other text after it, and the
 *              interface stays as it was. A list of DNS servers in one argument is still taken. Only exit codes,
 *              the address and route tables and the registry are looked at. At the end the interface is given back
 *              to DHCP and has the name servers it had before.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdio.h>

/* Every wait ends at a limit counted from the start, and no netsh begins past it: the cases at STEPS_LIMIT ms,
   the way back to DHCP at END_LIMIT ms */
#define STEPS_LIMIT 30000
#define END_LIMIT   55000
#define NETSH_WAIT  8000

static DWORD StartTime, Limit = STEPS_LIMIT;
static HANDLE Running;  /* a netsh that did not end in its wait */

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index, Address, Mask, Gateway;
static WCHAR Output[MAX_PATH];

typedef struct _STATE
{
    BOOL HasAddress;
    ULONG Addresses, DefaultRoutes;
    DWORD Dhcp;
    BYTE Gateways[256], NameServers[256];
    DWORD GatewaysSize, NameServersSize;
} STATE;

static void GetValue(HKEY Key, PCWSTR Value, PBYTE Data, DWORD Room, PDWORD Size)
{
    *Size = Room;
    if (RegQueryValueExW(Key, Value, NULL, NULL, Data, Size) != ERROR_SUCCESS)
        *Size = 0;
}

static void GetState(STATE *State)
{
    static BYTE Buffer[16384];
    MIB_IPADDRTABLE *Addresses = (MIB_IPADDRTABLE *)Buffer;
    MIB_IPFORWARDTABLE *Routes = (MIB_IPFORWARDTABLE *)Buffer;
    ULONG Size = sizeof(Buffer), i;
    DWORD ValueSize;
    HKEY Key;

    memset(State, 0, sizeof(*State));
    if (GetIpAddrTable(Addresses, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addresses->dwNumEntries; i++)
        {
            if (Addresses->table[i].dwIndex != Index)
                continue;
            State->Addresses++;
            if (Addresses->table[i].dwAddr == Address)
                State->HasAddress = TRUE;
        }
    }
    Size = sizeof(Buffer);
    if (GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Routes->dwNumEntries; i++)
            if (Routes->table[i].dwForwardIfIndex == Index && Routes->table[i].dwForwardDest == 0)
                State->DefaultRoutes++;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        GetValue(Key, L"EnableDHCP", (PBYTE)&State->Dhcp, sizeof(State->Dhcp), &ValueSize);
        GetValue(Key, L"DefaultGateway", State->Gateways, sizeof(State->Gateways), &State->GatewaysSize);
        /* read as a string as well: the last character stays zero */
        GetValue(Key, L"NameServer", State->NameServers, sizeof(State->NameServers) - sizeof(WCHAR),
                 &State->NameServersSize);
        RegCloseKey(Key);
    }
}

/* The milliseconds a wait of Want ms can have before the limit (0: none left) */
static ULONG TimeFor(ULONG Want)
{
    ULONG Elapsed = GetTickCount() - StartTime;

    if (Elapsed >= Limit)
        return 0;
    return min(Want, Limit - Elapsed);
}

/* Waits for a netsh that was left running. FALSE when it still runs */
static BOOL Settle(ULONG Want)
{
    if (!Running)
        return TRUE;
    if (WaitForSingleObject(Running, TimeFor(Want)) != WAIT_OBJECT_0)
        return FALSE;
    CloseHandle(Running);
    Running = NULL;
    return TRUE;
}

/* Runs a command with its output in a file. FALSE when it did not start or did not end in its wait; a command
   that is still running is not stopped, stopped half way it would leave the adapter half configured, and no other
   one begins beside it */
static BOOL Run(PWSTR Line, DWORD *Code, DWORD *Printed)
{
    ULONG Wait;
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE File;
    BOOL Ended = FALSE;

    *Code = (DWORD)-1;
    *Printed = 0;
    if (!Settle(NETSH_WAIT) || !(Wait = TimeFor(NETSH_WAIT)))
        return FALSE;
    File = CreateFileW(Output, GENERIC_WRITE, FILE_SHARE_READ, &Inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = File;
    si.hStdError = File;
    if (CreateProcessW(NULL, Line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        Ended = WaitForSingleObject(pi.hProcess, Wait) == WAIT_OBJECT_0;
        CloseHandle(pi.hThread);
        if (Ended)
        {
            GetExitCodeProcess(pi.hProcess, Code);
            CloseHandle(pi.hProcess);
        }
        else
        {
            Running = pi.hProcess;
        }
    }
    *Printed = GetFileSize(File, NULL);
    CloseHandle(File);
    return Ended;
}

static BOOL Netsh(PCWSTR Command, PCWSTR Arguments, DWORD *Code, DWORD *Printed)
{
    WCHAR Line[768];

    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface ip %s name=\"%s\" %s", Command, Name, Arguments);
    Line[ARRAYSIZE(Line) - 1] = 0;
    return Run(Line, Code, Printed);
}

/* The address and the name servers are to come from the DHCP server again */
static void SetDhcp(void)
{
    DWORD Code, Printed;
    STATE State;

    GetState(&State);
    if (!State.HasAddress || !State.Dhcp)
        Netsh(L"set address", L"source=dhcp", &Code, &Printed);
    Netsh(L"set dns", L"source=dhcp", &Code, &Printed);
}

/* Where source=dhcp does not bring the address and the default route back, the lease is renewed until they are
   there or the time is used. A renewal soon after a change can bring nothing */
static void Renew(void)
{
    WCHAR Line[] = L"ipconfig.exe /renew";
    DWORD Code, Printed;
    STATE State;

    for (;;)
    {
        GetState(&State);
        if ((State.HasAddress && State.DefaultRoutes) || !TimeFor(2000))
            break;
        Run(Line, &Code, &Printed);
        Sleep(TimeFor(2000));
    }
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

/* The NameServer value of the interface as it was at the start (an empty Value: there was none). Written to the
   registry directly, which needs no netsh and no time */
static void PutNameServers(const BYTE *Value)
{
    PCWSTR Servers = (PCWSTR)Value;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    if (Servers[0])
        RegSetValueExW(Key, L"NameServer", 0, REG_SZ, Value, (wcslen(Servers) + 1) * sizeof(WCHAR));
    else
        RegDeleteValueW(Key, L"NameServer");
    RegCloseKey(Key);
}

typedef struct _CASE
{
    PCWSTR Command;
    PCWSTR Arguments;   /* %1: an address beside the one of the interface, %2: its mask, %3: its gateway */
    DWORD Exit;         /* 1 for a gateway metric that is not taken, 0 for the other arguments */
} CASE;

START_TEST(NetshAddressText)
{
    static const CASE Cases[] =
    {
        { L"set dns",        L"source=static addr=192.0.2.53;DefGw=none;GwMetric=0" },
        { L"set dns",        L"source=static addr=192.0.2.53x" },
        { L"add dns",        L"addr=192.0.2.53;DynamicUpdate=0" },
        { L"delete dns",     L"addr=192.0.2.53x" },
        { L"set address",    L"source=static addr=%1!S!x mask=%2!S!" },
        { L"set address",    L"source=static addr=%1!S! mask=%2!S!x" },
        { L"set address",    L"source=static addr=%1!S! mask=%2!S! gateway=%3!S!x" },
        { L"set address",    L"source=static addr=%1!S! mask=%2!S! gateway=%3!S! gwmetric=1;DNS=192.0.2.53", 1 },
        { L"add address",    L"addr=%1!S!x mask=%2!S!" },
        { L"add address",    L"addr=%1!S! mask=%2!S!x" },
        { L"add address",    L"gateway=%3!S!x" },
        { L"add address",    L"gateway=%3!S! gwmetric=1x", 1 },
        { L"add address",    L"gateway=%3!S! gwmetric=10000", 1 },
        { L"delete address", L"addr=%1!S!x" },
        { L"delete address", L"gateway=%3!S!x" },
    };
    DWORD Code, Printed;
    WCHAR Temp[MAX_PATH], Arguments[256];
    char Other[16], MaskText[16], GatewayText[16];
    DWORD_PTR Values[3];
    STATE Initial, Before, After;
    struct in_addr In;
    BOOL Ended;
    ULONG i;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    GetTempFileNameW(Temp, L"nsh", 0, Output);
    In.s_addr = Address ^ htonl(0x40);
    strcpy(Other, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskText, inet_ntoa(In));
    In.s_addr = Gateway;
    strcpy(GatewayText, inet_ntoa(In));
    Values[0] = (DWORD_PTR)Other;
    Values[1] = (DWORD_PTR)MaskText;
    Values[2] = (DWORD_PTR)GatewayText;
    GetState(&Initial);
    Before = Initial;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        if (GetTickCount() - StartTime >= STEPS_LIMIT)
        {
            ok(FALSE, "out of time before case %lu\n", i);
            break;
        }
        Arguments[0] = 0;
        FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, Cases[i].Arguments, 0, 0,
                       Arguments, ARRAYSIZE(Arguments), (va_list *)Values);

        Ended = Netsh(Cases[i].Command, Arguments, &Code, &Printed);
        ok(Ended, "case %lu: netsh did not end\n", i);
        if (!Ended)
            break;
        ok(Code == Cases[i].Exit, "case %lu: exit code %lx\n", i, Code);
        ok(Printed != 0, "case %lu (%S %S): netsh said nothing\n", i, Cases[i].Command, Arguments);

        GetState(&After);
        ok(memcmp(&Before, &After, sizeof(Before)) == 0,
           "case %lu: the interface changed: address %d of %lu, default routes %lu, EnableDHCP %lu, name servers %lu bytes\n",
           i, After.HasAddress, After.Addresses, After.DefaultRoutes, After.Dhcp, After.NameServersSize);
        if (memcmp(&Before, &After, sizeof(Before)) != 0)
        {
            SetDhcp();
            GetState(&Before);
        }
    }

    /* two name servers in one argument */
    if (GetTickCount() - StartTime < STEPS_LIMIT)
    {
        WCHAR *Servers;

        Ended = Netsh(L"set dns", L"source=static addr=192.0.2.53,192.0.2.54", &Code, &Printed);
        ok(Ended && Code == 0, "list: netsh did not end well: %lx\n", Code);
        GetState(&After);
        Servers = (WCHAR *)After.NameServers;
        ok(After.NameServersSize && wcsstr(Servers, L"192.0.2.53") && wcsstr(Servers, L"192.0.2.54"),
           "list: the two name servers are not there\n");
    }
    else
    {
        ok(FALSE, "out of time before the list\n");
    }

    Limit = END_LIMIT;
    Settle(NETSH_WAIT);
    SetDhcp();
    Renew();
    if (Running)
        ok(WaitForSingleObject(Running, TimeFor(END_LIMIT)) == WAIT_OBJECT_0, "a command is still running\n");
    GetState(&After);
    ok(After.HasAddress && After.Dhcp && After.DefaultRoutes,
       "the adapter is not back: address %d, EnableDHCP %lu, default routes %lu\n",
       After.HasAddress, After.Dhcp, After.DefaultRoutes);

    /* the test name servers must not stay: where netsh did not take them away it is a failure, and they are removed */
    ok(!wcsstr((PCWSTR)After.NameServers, L"192.0.2."), "the test name servers are still set: %S\n",
       (PCWSTR)After.NameServers);
    if (wcscmp((PCWSTR)After.NameServers, (PCWSTR)Initial.NameServers))
    {
        PutNameServers(Initial.NameServers);
        GetState(&After);
    }
    ok(!wcscmp((PCWSTR)After.NameServers, (PCWSTR)Initial.NameServers), "the name servers are not as they were: %S\n",
       (PCWSTR)After.NameServers);

    DeleteFileW(Output);
}
