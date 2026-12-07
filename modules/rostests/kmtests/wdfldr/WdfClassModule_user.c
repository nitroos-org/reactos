/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassModule test, user-mode part: the loader's record of a class lives as long as a client is bound
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Uses the class library and the client drivers of WdfClassUnlink (wdfclassunlink_lib.sys, class "KmtUnl";
 * wdfclassunlink_drv.sys and wdfclassunlink_anchor.sys, two copies of one client). The loader makes a record
 * of the class (the module and the strings of its service and image name) when the first client binds, and
 * unloads the class library when the last client unbinds. The test checks, with the blocks of the pool tag
 * 'WdfL' the loader holds,
 *  - that the record is there while a client is bound,
 *  - that it is freed when the last client is gone, in 100 bind/unbind rounds of one client in each order of
 *    the unbinds (the class first, then the library, and the other way round), and
 *  - that it is not freed while another client is bound (two clients, either one unbinding first): the class
 *    library keeps its counters, which restart at zero when it is loaded again.
 */

#include <kmt_test.h>
#include <strsafe.h>
#include <ndk/exfuncs.h>

#define LIB_SERVICE     L"KmtUnl0101"
#define CLIENT_SERVICE  L"KmtWdfModule"
#define SECOND_SERVICE  L"KmtWdfModuleA"
#define SERVICES_KEY    L"SYSTEM\\CurrentControlSet\\Services\\"
#define ROUNDS          100
#define PAIR_ROUNDS     20

static
VOID
DeleteServiceByName(
    _In_ SC_HANDLE Scm,
    _In_ PCWSTR Name)
{
    SC_HANDLE Service;

    Service = OpenServiceW(Scm, Name, DELETE | SERVICE_STOP);
    if (Service)
    {
        SERVICE_STATUS Status;

        ControlService(Service, SERVICE_CONTROL_STOP, &Status);
        DeleteService(Service);
        CloseServiceHandle(Service);
    }
}

static
SC_HANDLE
CreateDriverService(
    _In_ SC_HANDLE Scm,
    _In_ PCWSTR Name,
    _In_ PCWSTR ImagePath)
{
    SC_HANDLE Service;

    Service = CreateServiceW(Scm, Name, NULL, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER,
                             SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, ImagePath,
                             NULL, NULL, NULL, NULL, NULL);
    ok(Service != NULL, "CreateService(%ls) failed with %lu\n", Name, GetLastError());
    return Service;
}

static
BOOL
ReadValue(
    _In_ PCWSTR Service,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    WCHAR Path[128];
    HKEY Key;
    DWORD Type, Size = sizeof(*Value);
    LONG Error;

    *Value = 0xFFFFFFFF;
    StringCbPrintfW(Path, sizeof(Path), SERVICES_KEY L"%ls", Service);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Value, &Size);
    RegCloseKey(Key);
    return Error == ERROR_SUCCESS;
}

static
VOID
WriteValue(
    _In_ PCWSTR Service,
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    WCHAR Path[128];
    HKEY Key;

    StringCbPrintfW(Path, sizeof(Path), SERVICES_KEY L"%ls", Service);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, Name, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
        RegCloseKey(Key);
    }
}

/* Blocks the loader holds: allocations minus frees of the tag 'WdfL' (paged and nonpaged) */
static
BOOL
LoaderBlocks(
    _Out_ PLONGLONG Blocks)
{
    NTSTATUS Status;
    ULONG Length = 256 * 1024, i;
    PSYSTEM_POOLTAG_INFORMATION Info;

    *Blocks = 0;
    for (;;)
    {
        Info = HeapAlloc(GetProcessHeap(), 0, Length);
        if (Info == NULL)
            return FALSE;
        Status = NtQuerySystemInformation(SystemPoolTagInformation, Info, Length, &Length);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Info);
        Length += 64 * 1024;
    }
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Info);
        return FALSE;
    }
    for (i = 0; i < Info->Count; i++)
    {
        PSYSTEM_POOLTAG Tag = &Info->TagInfo[i];

        if (Tag->TagUlong == 'LfdW')
        {
            *Blocks += (LONGLONG)Tag->PagedAllocs - Tag->PagedFrees +
                       (LONGLONG)Tag->NonPagedAllocs - Tag->NonPagedFrees;
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return TRUE;
}

static
BOOL
StopService(
    _In_ SC_HANDLE Service)
{
    SERVICE_STATUS Status;
    DWORD i;

    ControlService(Service, SERVICE_CONTROL_STOP, &Status);
    for (i = 0; i < 100; i++)
    {
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static BOOL Counted;

static
LONGLONG
Blocks(VOID)
{
    LONGLONG Value = 0;

    if (Counted)
        LoaderBlocks(&Value);
    return Value;
}

/* The counters of the class library; they start at zero each time its image is loaded */
static
VOID
CheckLibrary(
    _In_ PCSTR What,
    _In_ ULONG Index,
    _In_ DWORD ExpectBinds,
    _In_ DWORD ExpectUnbinds)
{
    DWORD Binds, Unbinds, Held;

    ReadValue(LIB_SERVICE, L"Binds", &Binds);
    ReadValue(LIB_SERVICE, L"Unbinds", &Unbinds);
    ReadValue(LIB_SERVICE, L"Held", &Held);
    ok(Binds == ExpectBinds && Unbinds == ExpectUnbinds && Held == ExpectBinds - ExpectUnbinds,
       "%s %lu: the class library saw %lu binds, %lu unbinds, holds %lu blocks, expected %lu, %lu, %lu\n",
       What, Index, Binds, Unbinds, Held, ExpectBinds, ExpectUnbinds, ExpectBinds - ExpectUnbinds);
}

static
BOOL
StartClient(
    _In_ SC_HANDLE Service,
    _In_ PCWSTR Name,
    _In_ PCSTR What,
    _In_ ULONG Index)
{
    DWORD Value;

    if (!StartServiceW(Service, 0, NULL))
    {
        ok(0, "%s %lu: start of %ls failed with %lu\n", What, Index, Name, GetLastError());
        return FALSE;
    }
    ok(ReadValue(Name, L"BindStatus", &Value) && Value == 0, "%s %lu: the bind returned 0x%08lx\n", What, Index, Value);
    return TRUE;
}

/* One client alone: a fresh class record and a fresh load of the class library each time */
static
BOOL
SoloRound(
    _In_ SC_HANDLE Client,
    _In_ PCSTR What,
    _In_ ULONG Index,
    _Out_opt_ PLONGLONG Bound)
{
    if (!StartClient(Client, CLIENT_SERVICE, What, Index))
        return FALSE;
    CheckLibrary(What, Index, 1, 0);
    if (Bound)
        *Bound = Blocks();
    ok(StopService(Client), "%s %lu: the client did not stop\n", What, Index);
    CheckLibrary(What, Index, 1, 1);
    return TRUE;
}

/*
 * Two clients on one class. First is started first (it makes the class record), Second after it; Stopped
 * says which of the two unbinds first. The record must stay until the other one has unbound too.
 */
static
BOOL
PairRound(
    _In_ SC_HANDLE First,
    _In_ PCWSTR FirstName,
    _In_ SC_HANDLE Second,
    _In_ PCWSTR SecondName,
    _In_ BOOL FirstGoesFirst,
    _In_ PCSTR What,
    _In_ ULONG Index,
    _In_ LONGLONG Idle,
    _In_ LONGLONG OneBound)
{
    SC_HANDLE Early = FirstGoesFirst ? First : Second;
    SC_HANDLE Late = FirstGoesFirst ? Second : First;
    LONGLONG Value;

    if (!StartClient(First, FirstName, What, Index) || !StartClient(Second, SecondName, What, Index))
        return FALSE;
    CheckLibrary(What, Index, 2, 0);
    ok(StopService(Early), "%s %lu: the first client did not stop\n", What, Index);
    /* The other client is still bound: the class library was not unloaded, and the record is still there */
    CheckLibrary(What, Index, 2, 1);
    Value = Blocks();
    ok(Value == OneBound, "%s %lu: the loader holds %I64d blocks with one client left, one client alone holds %I64d\n",
       What, Index, Value, OneBound);
    ok(StopService(Late), "%s %lu: the last client did not stop\n", What, Index);
    CheckLibrary(What, Index, 2, 2);
    Value = Blocks();
    ok(Value == Idle, "%s %lu: the loader holds %I64d blocks after the last unbind, %I64d before\n",
       What, Index, Value, Idle);
    return TRUE;
}

START_TEST(WdfClassModule)
{
    SC_HANDLE Scm, LibService = NULL, Client = NULL, Second = NULL;
    WCHAR LibPath[MAX_PATH], ClientPath[MAX_PATH], SecondPath[MAX_PATH];
    PWCHAR Slash;
    LONGLONG Idle, Alone = 0, Bound = 0, After;
    ULONG i, Mode, Order;

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Scm)
    {
        ok(0, "OpenSCManager failed with %lu\n", GetLastError());
        return;
    }
    if (!GetModuleFileNameW(NULL, LibPath, RTL_NUMBER_OF(LibPath)) || (Slash = wcsrchr(LibPath, L'\\')) == NULL)
    {
        ok(0, "No path of the test program\n");
        CloseServiceHandle(Scm);
        return;
    }
    StringCbCopyW(ClientPath, sizeof(ClientPath), LibPath);
    StringCbCopyW(SecondPath, sizeof(SecondPath), LibPath);
    StringCbCopyW(Slash + 1, sizeof(LibPath) - (Slash + 1 - LibPath) * sizeof(WCHAR), L"wdfclassunlink_lib.sys");
    Slash = wcsrchr(ClientPath, L'\\');
    StringCbCopyW(Slash + 1, sizeof(ClientPath) - (Slash + 1 - ClientPath) * sizeof(WCHAR), L"wdfclassunlink_drv.sys");
    Slash = wcsrchr(SecondPath, L'\\');
    StringCbCopyW(Slash + 1, sizeof(SecondPath) - (Slash + 1 - SecondPath) * sizeof(WCHAR), L"wdfclassunlink_anchor.sys");

    DeleteServiceByName(Scm, SECOND_SERVICE);
    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, LIB_SERVICE);
    LibService = CreateDriverService(Scm, LIB_SERVICE, LibPath);
    Client = CreateDriverService(Scm, CLIENT_SERVICE, ClientPath);
    Second = CreateDriverService(Scm, SECOND_SERVICE, SecondPath);
    if (!LibService || !Client || !Second)
        goto Done;

    /* The first start makes what the loader keeps for a client's first start; it is not counted */
    WriteValue(CLIENT_SERVICE, L"Mode", 0);
    if (!SoloRound(Client, "warm-up", 0, NULL))
        goto Done;

    Counted = LoaderBlocks(&Idle);
    if (!Counted)
        skip(FALSE, "SystemPoolTagInformation is not available\n");

    /* One client alone: the record is there while it is bound, gone after the unbind */
    if (!SoloRound(Client, "alone", 0, &Alone))
        goto Done;
    if (Counted)
    {
        trace("loader pool blocks: %I64d with no client, %I64d with one client bound\n", Idle, Alone);
        ok(Alone >= Idle + 4, "the loader holds %I64d blocks with a client bound, %I64d without: the class record is missing\n",
           Alone, Idle);
        After = Blocks();
        ok(After == Idle, "the loader holds %I64d blocks after the unbind, %I64d before the bind\n", After, Idle);
    }

    /* 100 rounds in each order of the unbinds: nothing is left behind */
    for (Mode = 0; Mode <= 1; Mode++)
    {
        BOOL Reported = FALSE;

        WriteValue(CLIENT_SERVICE, L"Mode", Mode);
        for (i = 1; i <= ROUNDS; i++)
        {
            if (!SoloRound(Client, Mode ? "library first" : "class first", i, &Bound))
                goto Done;
            if (Counted)
            {
                After = Blocks();
                /* One report per series: a leak would repeat in every round */
                if ((Bound != Alone || After != Idle) && !Reported)
                {
                    ok(0, "%s %lu: %I64d blocks with the client bound (expected %I64d), %I64d after the unbind (expected %I64d)\n",
                       Mode ? "library first" : "class first", i, Bound, Alone, After, Idle);
                    Reported = TRUE;
                }
            }
        }
        if (Counted)
        {
            After = Blocks();
            trace("loader pool blocks (%s): %I64d before, %I64d after %d rounds\n",
                  Mode ? "library first" : "class first", Idle, After, ROUNDS);
            ok(After == Idle, "the loader holds %I64d blocks more after %d binds and unbinds\n", After - Idle, ROUNDS);
        }
    }

    /* Two clients on one class, either one unbinding first, in both orders of the unbinds of a client */
    for (Mode = 0; Mode <= 1; Mode++)
    {
        WriteValue(CLIENT_SERVICE, L"Mode", Mode);
        for (Order = 0; Order <= 1; Order++)
        {
            for (i = 1; i <= PAIR_ROUNDS; i++)
            {
                if (!PairRound(Second, SECOND_SERVICE, Client, CLIENT_SERVICE, Order == 0,
                               Mode ? (Order ? "pair, library first, creator last" : "pair, library first, creator first") :
                                      (Order ? "pair, class first, creator last" : "pair, class first, creator first"),
                               i, Idle, Alone))
                    goto Done;
            }
        }
    }

    /* Reaching this line is the other half of the test: the machine did not stop */
    ok(1, "the system is still running\n");

Done:
    if (Second)
    {
        StopService(Second);
        CloseServiceHandle(Second);
    }
    if (Client)
    {
        StopService(Client);
        CloseServiceHandle(Client);
    }
    if (LibService)
        CloseServiceHandle(LibService);
    DeleteServiceByName(Scm, SECOND_SERVICE);
    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, LIB_SERVICE);
    CloseServiceHandle(Scm);
}
