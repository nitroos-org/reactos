/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An interface that is switched between a fixed address and DHCP in quick succession gets its lease:
 *              netsh sets the own address as a fixed one, source=dhcp, and both again at once, so that the second
 *              fixed address arrives while the DHCP client is choosing among the offers. The address and the default
 *              route must be back a few seconds after the last source=dhcp. At the end the lease is renewed until
 *              they are there.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdio.h>

/* Every wait ends at a limit counted from the start, and no netsh begins past it: the rounds at STEPS_LIMIT ms,
   the way back to DHCP at END_LIMIT ms */
#define STEPS_LIMIT 35000
#define END_LIMIT   55000
#define NETSH_WAIT  8000
#define LEASE_WAIT  8000
#define ROUNDS      3

static DWORD StartTime, Limit = STEPS_LIMIT;
static HANDLE Running;  /* a command that did not end in its wait */

static WCHAR Name[256];
static ULONG Index, Address, Mask, Gateway;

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
        return FALSE;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return FALSE;
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, Wait) != WAIT_OBJECT_0)
    {
        Running = pi.hProcess;
        return FALSE;
    }
    GetExitCodeProcess(pi.hProcess, &Code);
    CloseHandle(pi.hProcess);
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

/* DHCP is on, and the interface has the address of the start and a default route */
static BOOL IsBack(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    ULONG Size = sizeof(Buffer);

    if (GetAdaptersInfo((PIP_ADAPTER_INFO)Buffer, &Size) != NO_ERROR)
        return FALSE;
    for (A = (PIP_ADAPTER_INFO)Buffer; A; A = A->Next)
    {
        if (A->Index == Index)
            return A->DhcpEnabled && inet_addr(A->IpAddressList.IpAddress.String) == Address &&
                   inet_addr(A->GatewayList.IpAddress.String) == Gateway;
    }
    return FALSE;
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

/* The first adapter that takes its address from DHCP and has a gateway */
static BOOL FindAdapter(void)
{
    static BYTE Buffer[32768];
    PIP_ADAPTER_INFO A;
    PIP_ADAPTER_ADDRESSES B;
    ULONG Size = sizeof(Buffer);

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
    BOOL Ran, Back;
    ULONG i;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }

    for (i = 0; i < ROUNDS; i++)
    {
        if (!TimeFor(LEASE_WAIT))
        {
            ok(FALSE, "out of time before round %lu\n", i);
            break;
        }
        Ran = SetFixed() && SetDhcp() && SetFixed() && SetDhcp();
        ok(Ran, "round %lu: a netsh failed or did not end\n", i);
        if (!Ran)
            break;
        Back = WaitBack(LEASE_WAIT);
        ok(Back, "round %lu: no lease after source=dhcp\n", i);
        if (!Back)
        {
            /* the next round starts from a lease again */
            Run(Renew);
            if (!WaitBack(LEASE_WAIT))
                break;
        }
    }

    /* the way back: DHCP, and the lease renewed until address and default route are there */
    Limit = END_LIMIT;
    Settle(NETSH_WAIT);
    if (!IsBack())
        SetDhcp();
    while (!WaitBack(2000) && TimeFor(2000))
        Run(Renew);
    if (Running)
        ok(WaitForSingleObject(Running, TimeFor(END_LIMIT)) == WAIT_OBJECT_0, "a command is still running\n");
    ok(IsBack(), "the adapter is not back on DHCP with its address and gateway\n");
}
