/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A fixed address stays fixed while the adapter is disabled and enabled and while netsh switches between
 *              DHCP and the fixed address; an adapter on DHCP has a new lease after it was disabled and enabled; the
 *              DHCP service is the same process from start to end. At the end the adapter is enabled and on DHCP.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <winsvc.h>
#include <stdio.h>
#include <time.h>

/* Every wait ends at a limit counted from the start, and no netsh begins past it: the rounds at STEPS_LIMIT ms, the
   way back to DHCP at END_LIMIT ms, and the enable of an adapter that is still disabled then at LAST_LIMIT ms */
#define STEPS_LIMIT 40000
#define END_LIMIT   47000
#define LAST_LIMIT  55000
#define NETSH_WAIT  8000
#define BACK_WAIT   10000
#define SETTLE_TIME 4000    /* longer than the service waits between two looks at the adapters */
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

static BOOL SetAdmin(BOOL Enabled)
{
    WCHAR Line[768];

    _snwprintf(Line, ARRAYSIZE(Line), L"netsh.exe interface set interface name=\"%s\" admin=%s", Name,
               Enabled ? L"enabled" : L"disabled");
    Line[ARRAYSIZE(Line) - 1] = 0;
    return Run(Line);
}

/* NULL while the adapter is disabled */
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

/* DHCP is off and the fixed address is the only one */
static BOOL IsFixed(void)
{
    PIP_ADAPTER_INFO A = GetAdapter();

    return A && !A->DhcpEnabled && !A->IpAddressList.Next &&
           inet_addr(A->IpAddressList.IpAddress.String) == Address;
}

/* DHCP is on, the lease was obtained from Since on, and the adapter has the address of the start and a default route */
static BOOL IsBack(void)
{
    PIP_ADAPTER_INFO A = GetAdapter();

    return A && A->DhcpEnabled && A->LeaseObtained >= Since &&
           inet_addr(A->IpAddressList.IpAddress.String) == Address &&
           inet_addr(A->GatewayList.IpAddress.String) == Gateway;
}

static BOOL WaitFor(BOOL (*State)(void), ULONG Want)
{
    ULONG Start = GetTickCount(), Wait = TimeFor(Want);

    while (!State())
    {
        if (GetTickCount() - Start >= Wait)
            return FALSE;
        Sleep(200);
    }
    return TRUE;
}

/* A command of a round did not succeed */
static void CommandFailed(void)
{
    /* a command that did not end here shows at the end if it never ends */
    if (Running || !TimeFor(1))
        skip("a netsh did not end in time\n");
    else
        ok(FALSE, "a netsh failed\n");
}

/* The fixed address is there, and it is still there after the service has looked at the adapter again */
static BOOL CheckFixed(const char *What)
{
    BOOL There;
    ULONG Wait;

    Wait = TimeFor(BACK_WAIT);
    There = WaitFor(IsFixed, BACK_WAIT);
    if (There && (Wait = TimeFor(SETTLE_TIME)) == SETTLE_TIME)
    {
        Sleep(Wait);
        There = IsFixed();
    }
    else if (Wait < SETTLE_TIME)
    {
        skip("%s: no time left to look at the fixed address\n", What);
        return FALSE;
    }
    ok(There, "%s: the fixed address is not there\n", What);
    return There;
}

static DWORD DhcpServiceProcess(void)
{
    SERVICE_STATUS_PROCESS Status;
    SC_HANDLE Manager, Service;
    DWORD Needed, Process = 0;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return 0;
    Service = OpenServiceW(Manager, L"Dhcp", SERVICE_QUERY_STATUS);
    if (Service)
    {
        if (QueryServiceStatusEx(Service, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed) &&
            Status.dwCurrentState == SERVICE_RUNNING)
            Process = Status.dwProcessId;
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Process;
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

/* A lease obtained from Since on is there. FALSE when it is not, or when there was no time left to wait for it */
static BOOL CheckLease(const char *What)
{
    ULONG Wait = TimeFor(LEASE_WAIT);
    BOOL Back = WaitFor(IsBack, LEASE_WAIT);

    if (!Back && Wait < LEASE_WAIT)
    {
        skip("%s: the commands left only %lu ms to wait for the lease\n", What, Wait);
        return FALSE;
    }
    ok(Back, "%s: no lease\n", What);
    return Back;
}

/* Every switch to DHCP waits for its lease: this test is about the adapter, not about an exchange that is cut off */
static void TestRounds(void)
{
    int i;

    for (i = 0; i < 2; i++)
    {
        if (!SetFixed() || !SetAdmin(FALSE) || !SetAdmin(TRUE))
        {
            CommandFailed();
            return;
        }
        if (!CheckFixed("fixed address, disable and enable"))
            return;

        Since = time(NULL);
        if (!SetDhcp())
        {
            CommandFailed();
            return;
        }
        if (!CheckLease("fixed address to DHCP"))
            return;
    }

    /* the lease after the enable is a new one: its time has whole seconds */
    Sleep(TimeFor(1100));
    if (!SetAdmin(FALSE))
    {
        CommandFailed();
        return;
    }
    Since = time(NULL);
    if (!SetAdmin(TRUE))
    {
        CommandFailed();
        return;
    }
    CheckLease("DHCP, disable and enable");
}

START_TEST(NetshDhcpAdapter)
{
    WCHAR Renew[] = L"ipconfig.exe /renew";
    PIP_ADAPTER_INFO A;
    DWORD Process;

    StartTime = GetTickCount();
    if (!FindAdapter())
    {
        skip("no adapter that takes its address and gateway from DHCP\n");
        return;
    }
    Since = time(NULL);
    Process = DhcpServiceProcess();
    ok(Process != 0, "the DHCP service does not run\n");

    TestRounds();

    /* the way back: the adapter enabled, source=dhcp as long as DHCP is off, then renewals until the lease is there */
    Limit = END_LIMIT;
    Settle(NETSH_WAIT);
    while (!IsBack() && TimeFor(2000))
    {
        A = GetAdapter();
        if (!A)
            SetAdmin(TRUE);
        else if (!A->DhcpEnabled)
            SetDhcp();
        else
            Run(Renew);
        WaitFor(IsBack, 2000);
    }
    if (Running)
        ok(WaitForSingleObject(Running, TimeFor(END_LIMIT)) == WAIT_OBJECT_0, "a command is still running\n");
    A = GetAdapter();
    if (!A || !A->DhcpEnabled)
    {
        /* a disabled adapter does not tell what it is set to: its key is written either way, then it is enabled */
        ok(FALSE, "%s, DHCP is written to the registry\n", A ? "source=dhcp did not take" : "the adapter is disabled");
        WriteDhcpToRegistry();
        if (!A)
        {
            Limit = LAST_LIMIT;
            SetAdmin(TRUE);
        }
    }
    ok(IsBack(), "the adapter is not back on DHCP with a lease, its address and gateway\n");
    ok(DhcpServiceProcess() == Process, "the DHCP service is not the process of the start\n");
}
