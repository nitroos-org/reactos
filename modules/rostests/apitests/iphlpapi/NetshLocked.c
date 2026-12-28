/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ip while another process, this one, holds the network configuration lock: the
 *              commands that need the present configuration say so and end, set address source=static ends without
 *              a change either, and the interface stays as it was. The commands run side by side, each waits for the
 *              lock on its own.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <objbase.h>
#include <netcfgx.h>
#include <netcfgn.h>
#include <stdio.h>

/* Both count from the start of the test, so that it ends in time whatever does not answer */
#define CASES_LIMIT 35000   /* ms: a netsh of a case that still runs then is stopped */
#define END_LIMIT   55000   /* ms: nothing is waited for past this */

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index, Address, Mask;
static DWORD StartTime;

/* The milliseconds left until a limit */
static DWORD Until(DWORD Limit)
{
    DWORD Elapsed = GetTickCount() - StartTime;

    return Elapsed < Limit ? Limit - Elapsed : 0;
}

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
        GetValue(Key, L"NameServer", State->NameServers, sizeof(State->NameServers), &State->NameServersSize);
        RegCloseKey(Key);
    }
}

/* Starts netsh interface ip with its output in a file */
static HANDLE StartNetsh(PCWSTR Command, PCWSTR Arguments, PCWSTR Output)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    WCHAR Line[768];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE File;
    BOOL Started;

    File = CreateFileW(Output, GENERIC_WRITE, FILE_SHARE_READ, &Inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface ip %s name=\"%s\" %s", Command, Name, Arguments);
    Line[ARRAYSIZE(Line) - 1] = 0;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = File;
    si.hStdError = File;
    Started = CreateProcessW(NULL, Line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(File);
    if (!Started)
        return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

/* The first adapter that takes its address from DHCP and has a gateway */
static BOOL FindAdapter(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    PIP_ADAPTER_ADDRESSES B;
    ULONG Size = sizeof(Buffer), Gateway = 0;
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

typedef struct _CASE
{
    PCWSTR Command;
    PCWSTR Arguments;   /* %S: an address beside the one of the interface, then its mask */
    BOOL Says;          /* the command needs the present configuration and says that it cannot get it */
} CASE;

START_TEST(NetshLocked)
{
    static const CASE Cases[] =
    {
        { L"set address",    L"source=dhcp",                           TRUE },
        { L"add address",    L"addr=%S mask=%S",                       TRUE },
        { L"delete address", L"addr=%S",                               TRUE },
        { L"add dns",        L"addr=192.0.2.53",                       TRUE },
        { L"delete dns",     L"addr=192.0.2.53",                       TRUE },
        { L"set dns",        L"source=static addr=192.0.2.53",         TRUE },
        { L"set address",    L"source=static addr=%S mask=%S",         FALSE },
    };
    HANDLE Processes[ARRAYSIZE(Cases)];
    WCHAR Output[ARRAYSIZE(Cases)][MAX_PATH], Temp[MAX_PATH], Arguments[256];
    char Other[16], MaskText[16];
    struct in_addr In;
    STATE Before, After;
    INetCfg *Cfg = NULL;
    INetCfgLock *Lock = NULL;
    LPWSTR Holder = NULL;
    DWORD Code;
    HRESULT hr;
    ULONG i;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }

    hr = CoInitialize(NULL);
    if (FAILED(hr))
    {
        skip("CoInitialize failed: 0x%08lx\n", hr);
        return;
    }
    hr = CoCreateInstance(&CLSID_CNetCfg, NULL, CLSCTX_INPROC_SERVER, &IID_INetCfg, (void **)&Cfg);
    if (SUCCEEDED(hr))
        hr = INetCfg_QueryInterface(Cfg, &IID_INetCfgLock, (void **)&Lock);
    if (SUCCEEDED(hr))
        hr = INetCfgLock_AcquireWriteLock(Lock, 5000, L"apitest", &Holder);
    if (Holder)
        CoTaskMemFree(Holder);
    if (hr != S_OK)
    {
        skip("no network configuration lock: 0x%08lx\n", hr);
        goto done;
    }

    GetState(&Before);
    In.s_addr = Address ^ htonl(0x40);
    strcpy(Other, inet_ntoa(In));
    In.s_addr = Mask;
    strcpy(MaskText, inet_ntoa(In));
    GetTempPathW(ARRAYSIZE(Temp), Temp);

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        _snwprintf(Arguments, ARRAYSIZE(Arguments), Cases[i].Arguments, Other, MaskText);
        Arguments[ARRAYSIZE(Arguments) - 1] = 0;
        Output[i][0] = 0;
        GetTempFileNameW(Temp, L"nsh", 0, Output[i]);
        Processes[i] = StartNetsh(Cases[i].Command, Arguments, Output[i]);
    }

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        WIN32_FILE_ATTRIBUTE_DATA Data = { 0 };

        ok(Processes[i] != NULL, "case %lu: netsh did not start\n", i);
        if (!Processes[i])
            continue;
        if (WaitForSingleObject(Processes[i], Until(CASES_LIMIT)) != WAIT_OBJECT_0)
        {
            /* it has not got the lock, so it has configured nothing */
            ok(FALSE, "case %lu: netsh did not end\n", i);
            TerminateProcess(Processes[i], 99);
            WaitForSingleObject(Processes[i], min(Until(END_LIMIT), 500));
        }
        else
        {
            GetExitCodeProcess(Processes[i], &Code);
            ok(Code == 0, "case %lu: exit code %lx\n", i, Code);
            GetFileAttributesExW(Output[i], GetFileExInfoStandard, &Data);
            if (Cases[i].Says)
                ok(Data.nFileSizeLow != 0, "case %lu: netsh said nothing\n", i);
        }
        CloseHandle(Processes[i]);
        DeleteFileW(Output[i]);
    }

    GetState(&After);
    ok(memcmp(&Before, &After, sizeof(Before)) == 0,
       "the interface changed: address %d of %lu, default routes %lu, EnableDHCP %lu, name servers %lu bytes\n",
       After.HasAddress, After.Addresses, After.DefaultRoutes, After.Dhcp, After.NameServersSize);

    INetCfgLock_ReleaseWriteLock(Lock);

    /* none of the commands should have changed anything; give the interface back to DHCP if one did */
    if (memcmp(&Before, &After, sizeof(Before)) != 0)
    {
        static const PCWSTR Restore[] = { L"set address", L"set dns" };

        GetTempFileNameW(Temp, L"nsh", 0, Temp);
        for (i = 0; i < ARRAYSIZE(Restore); i++)
        {
            HANDLE Process = StartNetsh(Restore[i], L"source=dhcp", Temp);

            if (Process)
            {
                ok(WaitForSingleObject(Process, min(Until(END_LIMIT), 8000)) == WAIT_OBJECT_0,
                   "%S source=dhcp is still running\n", Restore[i]);
                CloseHandle(Process);
            }
        }
        DeleteFileW(Temp);
        GetState(&After);
        ok(memcmp(&Before, &After, sizeof(Before)) == 0, "the interface is not as it was\n");
    }

done:
    if (Lock)
        INetCfgLock_Release(Lock);
    if (Cfg)
        INetCfg_Release(Cfg);
    CoUninitialize();
}
