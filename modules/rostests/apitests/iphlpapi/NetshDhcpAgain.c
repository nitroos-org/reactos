/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An interface that is switched between a fixed address and DHCP in quick succession gets its lease:
 *              netsh sets the own address as a fixed one, source=dhcp, and both again at once, so that the second
 *              fixed address arrives while the DHCP client is choosing among the offers. A lease obtained after that,
 *              with the address and the default route, must be there in time for one repeated packet. At the end the
 *              interface is put back on DHCP.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <time.h>

/* Every wait ends at a limit counted from the start, and no netsh begins past it: the switches and the wait for the
   lease at STEPS_LIMIT ms, the way back to DHCP at END_LIMIT ms */
#define STEPS_LIMIT 30000
#define END_LIMIT   45000
#define NETSH_WAIT  8000
#define LEASE_WAIT  16000   /* the client repeats a lost packet after 5 to 14 seconds */

static DWORD StartTime, Limit = STEPS_LIMIT;
static HANDLE Running;  /* a command that did not end in its wait */

static WCHAR Name[256];
static WCHAR KeyName[200];
static ULONG Index, Address, Mask, Gateway;
static time_t Since;    /* a lease counts when it was obtained from then on */

/* The milliseconds a wait of Want ms can have before the limit (0: none left) */
static ULONG TimeFor(ULONG Want)
{
    ULONG Elapsed = GetTickCount() - StartTime;

    if (Elapsed >= Limit)
        return 0;
    return min(Want, Limit - Elapsed);
}

/* Waits for a command that was left running. FALSE when it still runs */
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

/* Runs a command. FALSE when it did not start, did not end in its wait or failed; a command that is still running is
   not stopped, stopped half way it would leave the adapter half configured, and no other one begins beside it */
static BOOL Run(PWSTR Line)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Code = 1;
    ULONG Wait;

    if (!Settle(NETSH_WAIT) || !(Wait = TimeFor(NETSH_WAIT)))
    {
        trace("%S: not started, no time or the last command still runs\n", Line);
        return FALSE;
    }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
    {
        trace("%S: not started, error %lu\n", Line, GetLastError());
        return FALSE;
    }
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, Wait) != WAIT_OBJECT_0)
    {
        trace("%S: still running after %lu ms\n", Line, Wait);
        Running = pi.hProcess;
        return FALSE;
    }
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hProcess);
    trace("%S: exit code %lu after %lu ms from the start\n", Line, Code, GetTickCount() - StartTime);
    return Code == 0;
}

static BOOL SetFixed(void)
{
    WCHAR Line[768];
    char AddressText[16], MaskText[16], GatewayText[16];
    struct in_addr In;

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
    return Run(Line);
}

static BOOL SetDhcp(void)
{
    WCHAR Line[768];

    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface ip set address name=\"%s\" source=dhcp", Name);
    Line[ARRAYSIZE(Line) - 1] = 0;
    return Run(Line);
}

static PIP_ADAPTER_INFO GetAdapter(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    ULONG Size = sizeof(Buffer);

    if (GetAdaptersInfo((PIP_ADAPTER_INFO)Buffer, &Size) != NO_ERROR)
        return NULL;
    for (A = (PIP_ADAPTER_INFO)Buffer; A && A->Index != Index; A = A->Next)
        ;
    return A;
}

/* DHCP is on, the lease was obtained from Since on, and the interface has the address of the start and a default
   route */
static BOOL IsBack(void)
{
    PIP_ADAPTER_INFO A = GetAdapter();

    return A && A->DhcpEnabled && A->LeaseObtained >= Since &&
           inet_addr(A->IpAddressList.IpAddress.String) == Address &&
           inet_addr(A->GatewayList.IpAddress.String) == Gateway;
}

static BOOL WaitBack(ULONG Want)
{
    ULONG Start = GetTickCount(), Wait = TimeFor(Want);

    while (!IsBack())
    {
        if (GetTickCount() - Start >= Wait)
            return FALSE;
        Sleep(200);
    }
    return TRUE;
}

/* The settings of DHCP written to the registry, for a netsh that does not manage it: no fixed address is left for a
   later start of the machine */
static void WriteDhcpToRegistry(void)
{
    static const WCHAR None[] = L"0.0.0.0\0";
    DWORD Enable = 1;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key) != ERROR_SUCCESS)
        return;
    RegSetValueExW(Key, L"EnableDHCP", 0, REG_DWORD, (const BYTE *)&Enable, sizeof(Enable));
    RegSetValueExW(Key, L"IPAddress", 0, REG_MULTI_SZ, (const BYTE *)None, sizeof(None));
    RegSetValueExW(Key, L"SubnetMask", 0, REG_MULTI_SZ, (const BYTE *)None, sizeof(None));
    RegCloseKey(Key);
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

START_TEST(NetshDhcpAgain)
{
    WCHAR Renew[] = L"ipconfig.exe /renew";
    PIP_ADAPTER_INFO A;
    ULONG Wait;
    BOOL Ran, Back;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    Since = time(NULL);

    Ran = SetFixed() && SetDhcp() && SetFixed();
    if (Ran)
    {
        Since = time(NULL);
        Ran = SetDhcp();
    }
    if (!Ran)
    {
        /* a command that did not end here shows below if it never ends */
        if (Running || !TimeFor(1))
            skip("a netsh did not end in time\n");
        else
            ok(FALSE, "a netsh failed\n");
    }
    else
    {
        Wait = TimeFor(LEASE_WAIT);
        Back = WaitBack(LEASE_WAIT);
        if (!Back && Wait < LEASE_WAIT)
            skip("the commands left only %lu ms to wait for the lease\n", Wait);
        else
            ok(Back, "no lease after source=dhcp\n");
    }

    /* the way back: source=dhcp as long as DHCP is off, then renewals until the lease is there */
    Limit = END_LIMIT;
    Settle(NETSH_WAIT);
    while (!IsBack() && TimeFor(2000))
    {
        A = GetAdapter();
        if (A && !A->DhcpEnabled)
            SetDhcp();
        else
            Run(Renew);
        WaitBack(2000);
    }
    if (Running)
        ok(WaitForSingleObject(Running, TimeFor(END_LIMIT)) == WAIT_OBJECT_0, "a command is still running\n");
    A = GetAdapter();
    if (A && !A->DhcpEnabled)
    {
        ok(FALSE, "source=dhcp did not take, DHCP is written to the registry\n");
        WriteDhcpToRegistry();
    }
    ok(IsBack(), "the adapter is not back on DHCP with a lease, its address and gateway\n");
}
