/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ip set address without a source: netsh says that the syntax is not valid and ends,
 *              with exit code 0 as for any command line it shows the usage for, and the interface stays as it was.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdio.h>

#define RUN_MAX     6000    /* ms one netsh of a case may take, then it is stopped */
#define STEPS_LIMIT 35000   /* ms after the start: no further netsh of the cases begins */
#define BACK_MAX    10000   /* ms the netsh of the way back is waited for; it is not stopped */

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index, Address, Gateway;
static WCHAR Output[MAX_PATH];

typedef struct _STATE
{
    BOOL HasAddress;
    ULONG DefaultRoutes;
    DWORD Dhcp;
    BYTE Gateways[256];
    DWORD GatewaysSize;
} STATE;

static void GetState(STATE *State)
{
    static BYTE Buffer[16384];
    MIB_IPADDRTABLE *Addresses = (MIB_IPADDRTABLE *)Buffer;
    MIB_IPFORWARDTABLE *Routes = (MIB_IPFORWARDTABLE *)Buffer;
    ULONG Size = sizeof(Buffer), i;
    DWORD ValueSize = sizeof(State->Dhcp);
    HKEY Key;

    memset(State, 0, sizeof(*State));
    if (GetIpAddrTable(Addresses, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addresses->dwNumEntries; i++)
            if (Addresses->table[i].dwIndex == Index && Addresses->table[i].dwAddr == Address)
                State->HasAddress = TRUE;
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
        RegQueryValueExW(Key, L"EnableDHCP", NULL, NULL, (PBYTE)&State->Dhcp, &ValueSize);
        State->GatewaysSize = sizeof(State->Gateways);
        if (RegQueryValueExW(Key, L"DefaultGateway", NULL, NULL, State->Gateways,
                             &State->GatewaysSize) != ERROR_SUCCESS)
            State->GatewaysSize = 0;
        RegCloseKey(Key);
    }
}

/* Runs netsh with its output in a file. FALSE when it did not start or did not end in Wait ms; it is stopped then,
   unless Stop is FALSE: a netsh that configures the interface, stopped half way, would leave it half configured */
static BOOL Netsh(PCWSTR Arguments, ULONG Wait, BOOL Stop, DWORD *Code, DWORD *Printed)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    WCHAR Line[768];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE File;
    BOOL Ended = FALSE;

    *Code = (DWORD)-1;
    *Printed = 0;
    File = CreateFileW(Output, GENERIC_WRITE, FILE_SHARE_READ, &Inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface ip set address name=\"%s\" %s", Name, Arguments);
    Line[ARRAYSIZE(Line) - 1] = 0;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = File;
    si.hStdError = File;
    if (CreateProcessW(NULL, Line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        Ended = WaitForSingleObject(pi.hProcess, Wait) == WAIT_OBJECT_0;
        if (Ended)
        {
            GetExitCodeProcess(pi.hProcess, Code);
        }
        else if (Stop)
        {
            TerminateProcess(pi.hProcess, 99);
            WaitForSingleObject(pi.hProcess, 2000);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    *Printed = GetFileSize(File, NULL);
    CloseHandle(File);
    return Ended;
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

START_TEST(NetshSetNoSource)
{
    /* %S: the gateway the interface has, so that a command that did change something would leave it in reach */
    static const WCHAR *const Cases[] =
    {
        L"",
        L"gateway=%S",
        L"gateway=%S gwmetric=1",
        L"gateway=none",
        L"gateway=none gwmetric=1",
        L"gateway=",
    };
    DWORD Start = GetTickCount(), Code, Printed;
    WCHAR Temp[MAX_PATH], Arguments[256];
    STATE Before, After;
    struct in_addr In;
    ULONG i;

    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    GetTempFileNameW(Temp, L"nsh", 0, Output);
    GetState(&Before);
    In.s_addr = Gateway;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        BOOL Ended;

        if (GetTickCount() - Start >= STEPS_LIMIT)
        {
            ok(FALSE, "out of time before case %lu\n", i);
            break;
        }
        _snwprintf(Arguments, ARRAYSIZE(Arguments), Cases[i], inet_ntoa(In));
        Arguments[ARRAYSIZE(Arguments) - 1] = 0;

        Ended = Netsh(Arguments, RUN_MAX, TRUE, &Code, &Printed);
        ok(Ended, "'%S': netsh did not end\n", Arguments);
        ok(Code == 0, "'%S': exit code %lx\n", Arguments, Code);
        ok(Printed != 0, "'%S': netsh said nothing\n", Arguments);

        GetState(&After);
        ok(memcmp(&Before, &After, sizeof(Before)) == 0,
           "'%S': the interface changed: address %d, default routes %lu, EnableDHCP %lu\n",
           Arguments, After.HasAddress, After.DefaultRoutes, After.Dhcp);
    }

    /* none of the commands should have changed anything; give the interface back to DHCP if one did */
    GetState(&After);
    if (memcmp(&Before, &After, sizeof(Before)) != 0)
    {
        BOOL Ended = Netsh(L"source=dhcp", BACK_MAX, FALSE, &Code, &Printed);

        GetState(&After);
        ok(Ended && memcmp(&Before, &After, sizeof(Before)) == 0, "the interface is not as it was\n");
    }

    DeleteFileW(Output);
}
