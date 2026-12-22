/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ip add address adds the address to an interface that has a fixed address (the table
 *              of GetIpAddrTable lists it with its mask), keeps it over a restart of the interface, leaves the table
 *              as it is when the address is there already, and does not add to an interface that takes its address
 *              from DHCP. Only exit codes and the address table are looked at, not the text netsh prints. The
 *              adapter is given back to DHCP on every way out, also after a failed check. The steps stop after 20 s;
 *              the commands that give the adapter back to DHCP are never killed (a command stopped half way would leave
 *              the adapter with its fixed configuration), they have up to 25 s each, one retry, and the row ends 140 s
 *              after its start at the latest. A good build takes under 10 s. A fixed address with a gateway keeps its
 *              default route over a restart, and a list of 33 addresses in the registry (longer than the block the
 *              first address used to be read in) survives a restart.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <stdio.h>

#define FIRST   0x014da8c0  /* 192.168.77.1 */
#define SECOND  0x024da8c0  /* 192.168.77.2 */
#define MASK24  0x00ffffff

static WCHAR Name[256];
static char AdapterGuid[64];
static ULONG Index;
static WCHAR Out[MAX_PATH];
static DWORD StartTime;
static BOOL Failed;

#define STEPS_LIMIT    20000   /* ms after the start: no further step of the test begins */
#define RUN_MAX        6000    /* ms one command of a step may take, then it is stopped */
#define WAIT_MAX       8000    /* ms one wait for the address table may take */
#define RESTART_DISABLE_MAX  6000   /* ms the disable of a restart may take, then it is stopped */
#define RESTART_ENABLE_MAX   15000  /* ms the enable of a restart may take; it is never stopped, an interface left disabled has no address */

/* The way back to DHCP: these commands are waited for and not stopped. Worst case after the steps: 8 + (25 + 8 + 10 + 4)
   + (25 + 8) = 88 s, so 20 + 88 = 108 s; a restart that begins before the 20 s may run 6 + 3 + 15 + 8 = 32 s longer, so 140 s */
#define RESTORE_ENABLE_MAX  8000
#define RESTORE_SET_MAX     25000
#define RESTORE_RENEW_MAX   10000

#define RUN_STILL      (-2)    /* the command is still running: it was not stopped */

#define GATEWAY   0xfe4da8c0  /* 192.168.77.254 */
#define GWMETRIC  7

/* The milliseconds a step that may take Want ms can have before Limit (0: none left) */
static ULONG Budget(ULONG Limit, ULONG Want)
{
    ULONG Elapsed = GetTickCount() - StartTime;

    if (Elapsed >= Limit)
        return 0;
    return min(Want, Limit - Elapsed);
}

/* Runs a command line through cmd with its output in a file; returns the exit code, -1 when it did not run. When it
   does not end in Wait ms it is stopped (-1), or with Kill FALSE left running (RUN_STILL) */
static LONG RunEx(PCWSTR Command, ULONG Wait, BOOL Kill)
{
    WCHAR Line[768];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Code = (DWORD)-1;

    if (!Wait)
        return -1;
    _snwprintf(Line, ARRAYSIZE(Line), L"cmd.exe /c %s > \"%s\" 2>&1", Command, Out);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return -1;
    if (WaitForSingleObject(pi.hProcess, Wait) == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(pi.hProcess, &Code);
    }
    else if (Kill)
    {
        TerminateProcess(pi.hProcess, 99);
        Code = (DWORD)-1;
    }
    else
    {
        Code = (DWORD)RUN_STILL;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (LONG)Code;
}

/* A command of a step: stopped after RUN_MAX ms or when the time of the steps is used */
static LONG Run(PCWSTR Command, ULONG Limit)
{
    return RunEx(Command, Budget(Limit, RUN_MAX), TRUE);
}

/* The mask the interface has for the address, or 0 when it does not have it */
static ULONG MaskOf(ULONG Address)
{
    MIB_IPADDRTABLE *Table;
    ULONG Size = 0, i, Mask = 0;

    GetIpAddrTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpAddrTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
            if (Table->table[i].dwAddr == Address && Table->table[i].dwIndex == Index)
                Mask = Table->table[i].dwMask;
    }
    free(Table);
    return Mask;
}

/* How many times the table lists the address on the interface */
static ULONG CountOf(ULONG Address)
{
    MIB_IPADDRTABLE *Table;
    ULONG Size = 0, i, Count = 0;

    GetIpAddrTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpAddrTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
            if (Table->table[i].dwAddr == Address && Table->table[i].dwIndex == Index)
                Count++;
    }
    free(Table);
    return Count;
}

static BOOL WaitForAddressMs(ULONG Address, ULONG Wait)
{
    ULONG Waited;

    for (Waited = 0; Waited < Wait; Waited += 250)
    {
        if (MaskOf(Address))
            return TRUE;
        Sleep(250);
    }
    return MaskOf(Address) != 0;
}

static BOOL WaitForAddress(ULONG Address, ULONG Limit)
{
    return WaitForAddressMs(Address, Budget(Limit, WAIT_MAX));
}

/* An address of the interface that is not one of the test's and not a link-local one */
static BOOL HasDhcpAddress(void)
{
    MIB_IPADDRTABLE *Table;
    ULONG Size = 0, j;
    BOOL Found = FALSE;

    GetIpAddrTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpAddrTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (j = 0; j < Table->dwNumEntries; j++)
            if (Table->table[j].dwIndex == Index && Table->table[j].dwAddr &&
                (Table->table[j].dwAddr & 0xffff) != 0xa8c0 && (Table->table[j].dwAddr & 0xffff) != 0xfea9)
                Found = TRUE;
    }
    free(Table);
    return Found;
}

/* The adapter that the test uses: the first with an address that is not a loopback or link-local one, if it takes its
   address from DHCP */
static BOOL FindAdapter(void)
{
    ULONG Size = 0, i;
    MIB_IPADDRTABLE *Table;
    PIP_ADAPTER_ADDRESSES Adapters, A;
    BOOL Dhcp = FALSE;

    GetIpAddrTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (!Table || GetIpAddrTable(Table, &Size, FALSE) != NO_ERROR)
    {
        free(Table);
        return FALSE;
    }
    for (i = 0; i < Table->dwNumEntries && !Index; i++)
        if (Table->table[i].dwAddr && (ntohl(Table->table[i].dwAddr) >> 24) != 127 &&
            (ntohl(Table->table[i].dwAddr) >> 16) != 0xa9fe)
            Index = Table->table[i].dwIndex;
    free(Table);
    if (!Index)
        return FALSE;

    Size = 0;
    GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, NULL, &Size);
    Adapters = malloc(Size);
    if (!Adapters || GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                          NULL, Adapters, &Size) != NO_ERROR)
    {
        free(Adapters);
        return FALSE;
    }
    for (A = Adapters; A; A = A->Next)
    {
        if (A->IfIndex == Index)
        {
            wcsncpy(Name, A->FriendlyName, ARRAYSIZE(Name) - 1);
            strncpy(AdapterGuid, A->AdapterName, sizeof(AdapterGuid) - 1);
            Dhcp = (A->Flags & IP_ADAPTER_DHCP_ENABLED) != 0;
        }
    }
    free(Adapters);
    return Name[0] && Dhcp;
}

/* A step of the test: a check that fails stops the steps, the way back to DHCP is always taken */
static BOOL Step(BOOL Condition, const char *What)
{
    ok(Condition, "%s\n", What);
    if (!Condition)
        Failed = TRUE;
    return Condition;
}

static BOOL CanGo(void)
{
    if (!Failed && !Budget(STEPS_LIMIT, 1))
    {
        ok(FALSE, "the steps take longer than %lu s\n", (ULONG)(STEPS_LIMIT / 1000));
        Failed = TRUE;
    }
    return !Failed;
}

/* A restart of the interface: it is disabled, the table is waited for to lose the first address (up to 3 s) and it is enabled.
   The enable is not subject to the time of the steps and is not stopped: it is a part of the restart, an interface that was
   disabled and not enabled has no address (a build under load can take several seconds for the netsh command). The address is
   then waited for up to WAIT_MAX after the enable has ended, whatever time of the steps is left. */
static BOOL RestartInterface(void)
{
    WCHAR Command[512];
    ULONG Waited;
    LONG Code;

    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface set interface name=\"%s\" admin=disabled", Name);
    RunEx(Command, RESTART_DISABLE_MAX, TRUE);
    for (Waited = 0; Waited < 3000 && MaskOf(FIRST); Waited += 100)
        Sleep(100);
    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface set interface name=\"%s\" admin=enabled", Name);
    Code = RunEx(Command, RESTART_ENABLE_MAX, FALSE);
    return Step(Code == 0, "the enable of the interface did not end with success in time");
}

/* After a restart: the address is on the interface again within WAIT_MAX of the end of the enable */
static BOOL WaitAfterRestart(ULONG Address, const char *What)
{
    return Step(WaitForAddressMs(Address, WAIT_MAX), What);
}

/* A long list of addresses in the registry (the first one and 32 more, the most the stack takes: the list is longer than the
   block the first address used to be read in) and a restart of the interface: all of them are on the interface again */
#define LIST_COUNT   33
#define LIST_FIRST   10   /* 192.168.77.10 and on */

static BOOL WriteLongList(void)
{
    WCHAR KeyName[160], Addresses[LIST_COUNT * 16 + 1], Masks[LIST_COUNT * 16 + 1];
    PWCHAR A = Addresses, M = Masks;
    HKEY Key;
    LONG Error;
    ULONG i;
    WCHAR Guid[64];

    MultiByteToWideChar(CP_ACP, 0, AdapterGuid, -1, Guid, ARRAYSIZE(Guid));
    _snwprintf(KeyName, ARRAYSIZE(KeyName), L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%s", Guid);
    for (i = 0; i < LIST_COUNT; i++)
    {
        A += _snwprintf(A, 16, L"192.168.77.%lu", i ? LIST_FIRST + i - 1 : 1) + 1;
        M += _snwprintf(M, 16, L"255.255.255.0") + 1;
    }
    *A++ = 0;
    *M++ = 0;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    Error = RegSetValueExW(Key, L"IPAddress", 0, REG_MULTI_SZ, (PBYTE)Addresses, (DWORD)((A - Addresses) * sizeof(WCHAR)));
    if (Error == ERROR_SUCCESS)
        Error = RegSetValueExW(Key, L"SubnetMask", 0, REG_MULTI_SZ, (PBYTE)Masks, (DWORD)((M - Masks) * sizeof(WCHAR)));
    RegCloseKey(Key);
    return Error == ERROR_SUCCESS;
}

static ULONG CountListAddresses(void)
{
    ULONG i, Found = 0;

    for (i = 0; i < LIST_COUNT; i++)
        if (MaskOf(htonl(0xc0a84d00 | (i ? LIST_FIRST + i - 1 : 1))) == MASK24)
            Found++;
    return Found;
}

/* Whether the IPAddress value of the interface in the registry still lists an address of the test */
static BOOL RegistryListLeft(void)
{
    WCHAR KeyName[160], Guid[64];
    PWCHAR Value, P;
    HKEY Key;
    DWORD Size = 0, Type;
    BOOL Left = FALSE;

    MultiByteToWideChar(CP_ACP, 0, AdapterGuid, -1, Guid, ARRAYSIZE(Guid));
    _snwprintf(KeyName, ARRAYSIZE(KeyName), L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%s", Guid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(Key, L"IPAddress", NULL, &Type, NULL, &Size) == ERROR_SUCCESS && Size)
    {
        Value = calloc(1, Size + 2 * sizeof(WCHAR));
        if (Value && RegQueryValueExW(Key, L"IPAddress", NULL, &Type, (PBYTE)Value, &Size) == ERROR_SUCCESS)
        {
            for (P = Value; *P; P += wcslen(P) + 1)
                if (!wcsncmp(P, L"192.168.77.", 11))
                    Left = TRUE;
        }
        free(Value);
    }
    RegCloseKey(Key);
    return Left;
}

/* The default routes of the interface through the gateway of the test: how many, and the metric of the first one */
static ULONG GatewayRoutes(ULONG *Metric)
{
    MIB_IPFORWARDTABLE *Table;
    ULONG Size = 0, i, Count = 0;

    *Metric = 0;
    GetIpForwardTable(NULL, &Size, FALSE);
    Table = malloc(Size);
    if (Table && GetIpForwardTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
        {
            MIB_IPFORWARDROW *Row = &Table->table[i];

            if (Row->dwForwardDest == 0 && Row->dwForwardMask == 0 && Row->dwForwardNextHop == GATEWAY &&
                Row->dwForwardIfIndex == Index)
            {
                if (!Count)
                    *Metric = Row->dwForwardMetric1;
                Count++;
            }
        }
    }
    free(Table);
    return Count;
}

static BOOL WaitForGateway(void)
{
    ULONG Wait = Budget(STEPS_LIMIT, WAIT_MAX), Waited, Metric;

    for (Waited = 0; Waited < Wait; Waited += 250)
    {
        if (GatewayRoutes(&Metric))
            return TRUE;
        Sleep(250);
    }
    return GatewayRoutes(&Metric) != 0;
}

/* The adapter is as it was: an address from DHCP, none of the fixed ones, the gateway route and the list in the registry gone */
static BOOL IsRestored(void)
{
    ULONG Metric;

    return HasDhcpAddress() && MaskOf(SECOND) == 0 && CountListAddresses() == 0 && !RegistryListLeft() &&
           GatewayRoutes(&Metric) == 0;
}

static BOOL WaitForRestored(ULONG Wait)
{
    ULONG Waited;

    for (Waited = 0; Waited < Wait; Waited += 250)
    {
        if (IsRestored())
            return TRUE;
        Sleep(250);
    }
    return IsRestored();
}

/* The way back to DHCP. The commands are not stopped when they take long: a netsh that is killed half way leaves the
   interface with its fixed configuration for every later test. The switch to DHCP is tried a second time when the
   first one did not bring the adapter back. */
static void BackToDhcp(void)
{
    WCHAR Command[512];
    LONG Code = -1;
    BOOL Done = FALSE;
    ULONG Try;
    ULONG Metric;

    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface set interface name=\"%s\" admin=enabled", Name);
    RunEx(Command, RESTORE_ENABLE_MAX, FALSE);
    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface ip set address name=\"%s\" source=dhcp", Name);
    for (Try = 0; Try < 2 && !Done; Try++)
    {
        Code = RunEx(Command, RESTORE_SET_MAX, FALSE);
        if (Code == RUN_STILL)
        {
            /* it is still working: no second one next to it, wait for the result */
            Done = WaitForRestored(RESTORE_SET_MAX);
            break;
        }
        Done = WaitForRestored(8000);
        if (!Done && !Try)
        {
            /* the lease is asked for again */
            RunEx(L"ipconfig /renew", RESTORE_RENEW_MAX, FALSE);
            Done = WaitForRestored(4000);
        }
    }
    ok(Code == 0, "set address dhcp: %ld\n", Code);
    ok(HasDhcpAddress(), "no DHCP address after the interface went back to DHCP\n");
    ok(MaskOf(FIRST) == 0 && MaskOf(SECOND) == 0, "an address of the fixed configuration is still there (%08lx %08lx)\n",
       MaskOf(FIRST), MaskOf(SECOND));
    ok(CountListAddresses() == 0, "%lu addresses of the long list are still on the interface\n", CountListAddresses());
    ok(!RegistryListLeft(), "the list of fixed addresses is still in the registry\n");
    ok(GatewayRoutes(&Metric) == 0, "the default route of the fixed configuration is still there\n");
}

START_TEST(NetshAddAddress)
{
    WCHAR Command[512];
    LONG Code;

    StartTime = GetTickCount();
    GetTempPathW(MAX_PATH, Out);
    wcscat(Out, L"netshaddaddress.txt");

    if (!FindAdapter())
    {
        skip("no adapter that takes its address from DHCP\n");
        return;
    }

    /* an interface on DHCP: nothing is added */
    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface ip add address name=\"%s\" addr=192.168.77.2 mask=255.255.255.0", Name);
    Run(Command, STEPS_LIMIT);
    Step(MaskOf(SECOND) == 0, "an address was added to an interface on DHCP");

    /* a fixed address with a gateway: the default route is there, and after a restart of the interface it is there
       again with the same metric */
    if (CanGo())
    {
        ULONG Metric = 0, MetricAfter = 0;

        _snwprintf(Command, ARRAYSIZE(Command),
                   L"netsh interface ip set address name=\"%s\" source=static addr=192.168.77.1 mask=255.255.255.0 "
                   L"gateway=192.168.77.254 gwmetric=%d", Name, GWMETRIC);
        Code = Run(Command, STEPS_LIMIT);
        Step(Code == 0, "set address to a fixed one with a gateway failed");
        if (!Failed)
            Step(WaitForAddress(FIRST, STEPS_LIMIT), "the fixed address with a gateway is not on the interface");
        if (!Failed)
        {
            Step(WaitForGateway(), "the default route of the gateway is not there");
            GatewayRoutes(&Metric);
            trace("the metric of the default route of the gateway: %lu\n", Metric);
        }
        if (!Failed)
        {
            if (RestartInterface())
                WaitAfterRestart(FIRST, "the fixed address with a gateway did not come back after a restart");
        }
        if (!Failed)
        {
            Step(WaitForGateway(), "the default route of the gateway did not come back after a restart");
            Step(GatewayRoutes(&MetricAfter) == 1 && MetricAfter == Metric, "the default route changed over the restart");
            if (Failed)
                trace("the metric of the default route after the restart: %lu, before %lu\n", MetricAfter, Metric);
        }
    }

    /* a fixed address, then a second one */
    if (CanGo())
    {
        _snwprintf(Command, ARRAYSIZE(Command),
                   L"netsh interface ip set address name=\"%s\" source=static addr=192.168.77.1 mask=255.255.255.0", Name);
        Code = Run(Command, STEPS_LIMIT);
        Step(Code == 0, "set address to a fixed one failed");
        if (!Failed)
            Step(WaitForAddress(FIRST, STEPS_LIMIT), "the fixed address is not on the interface");
    }

    _snwprintf(Command, ARRAYSIZE(Command), L"netsh interface ip add address name=\"%s\" addr=192.168.77.2 mask=255.255.255.0", Name);
    if (CanGo())
    {
        Code = Run(Command, STEPS_LIMIT);
        Step(Code == 0, "add address failed");
        if (!Failed)
            Step(WaitForAddress(SECOND, STEPS_LIMIT), "the second address is not on the interface");
        if (!Failed)
        {
            Step(MaskOf(SECOND) == MASK24, "the mask of the second address is not 255.255.255.0");
            Step(MaskOf(FIRST) == MASK24, "the first address changed");
        }
    }

    /* the same address again: the table does not change */
    if (CanGo())
    {
        Run(Command, STEPS_LIMIT);
        Step(CountOf(SECOND) == 1 && CountOf(FIRST) == 1 && MaskOf(SECOND) == MASK24 && MaskOf(FIRST) == MASK24,
             "the addresses changed by the second add");
    }

    /* a restart of the interface keeps both */
    if (CanGo())
    {
        if (RestartInterface() && WaitAfterRestart(FIRST, "the fixed address did not come back after a restart"))
            Step(WaitForAddressMs(SECOND, WAIT_MAX) && MaskOf(SECOND) == MASK24,
                 "the added address did not come back after a restart");
    }

    /* a list of 33 addresses survives a restart */
    if (CanGo())
    {
        Step(WriteLongList(), "the list of addresses could not be written to the registry");
        if (!Failed)
        {
            if (RestartInterface())
                WaitAfterRestart(FIRST, "the first address of a long list did not come back after a restart");
        }
        if (!Failed)
        {
            ULONG Wait = Budget(STEPS_LIMIT, WAIT_MAX), Waited;

            for (Waited = 0; Waited < Wait && CountListAddresses() != LIST_COUNT; Waited += 250)
                Sleep(250);
            ok(CountListAddresses() == LIST_COUNT, "%lu of %u addresses of a long list are on the interface after a restart\n",
               CountListAddresses(), (unsigned)LIST_COUNT);
        }
    }

    /* back to DHCP: the added address is gone with the fixed one */
    BackToDhcp();
    DeleteFileW(Out);
}
