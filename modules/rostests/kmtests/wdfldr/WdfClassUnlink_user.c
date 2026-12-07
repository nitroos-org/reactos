/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassUnlink test, user-mode part: a client that really binds to a class library and unbinds
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * wdfclassunlink_lib.sys is a class library (class "KmtUnl", service KmtUnl0101) and wdfclassunlink_drv.sys a
 * client of the KMDF library that binds to it in DriverEntry and unbinds when it unloads, as usbxhci does
 * with ucx01000. The loader keeps one record per bound client. A second copy of the client
 * (wdfclassunlink_anchor.sys) stays bound during the test, so that the class itself is made once and not
 * again in every round. The test starts and stops the first client 100 times and checks
 *  - every bind reaches the class library and every unbind too (counters the class library publishes), and
 *  - the pool the loader holds (tag 'WdfL') is the same after 100 rounds as before them: the record of a client
 *    is freed when the client unbinds.
 * A second series of 5 rounds has the client unbind the library before the class (Mode 1): the unlink of the
 * class record must not touch the library's record of the client, which is freed by then.
 */

#include <kmt_test.h>
#include <strsafe.h>
#include <ndk/exfuncs.h>

#define LIB_SERVICE     L"KmtUnl0101"
#define CLIENT_SERVICE  L"KmtWdfUnlink"
#define ANCHOR_SERVICE  L"KmtWdfUnlinkA"
#define SERVICES_KEY    L"SYSTEM\\CurrentControlSet\\Services\\"
#define ROUNDS          100
#define MODE1_ROUNDS    5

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

/*
 * One start and stop of the client. The class library has the anchor bound all along, so it is not unloaded
 * and its counters add up: a start is one bind more, a stop one unbind more and the blocks it holds go back.
 */
static
BOOL
Round(
    _In_ SC_HANDLE Client,
    _In_ PCSTR What,
    _In_ ULONG Index)
{
    DWORD Binds, Unbinds, Held, Value;

    ReadValue(LIB_SERVICE, L"Binds", &Binds);
    ReadValue(LIB_SERVICE, L"Unbinds", &Unbinds);
    ReadValue(LIB_SERVICE, L"Held", &Held);

    if (!StartServiceW(Client, 0, NULL))
    {
        ok(0, "%s %lu: start of the client failed with %lu\n", What, Index, GetLastError());
        return FALSE;
    }
    ok(ReadValue(CLIENT_SERVICE, L"BindStatus", &Value) && Value == 0,
       "%s %lu: the bind returned 0x%08lx\n", What, Index, Value);
    ReadValue(LIB_SERVICE, L"Binds", &Value);
    ok(Value == Binds + 1, "%s %lu: the class library saw %lu binds more, expected 1\n", What, Index, Value - Binds);

    ok(StopService(Client), "%s %lu: the client did not stop\n", What, Index);
    ReadValue(LIB_SERVICE, L"Unbinds", &Value);
    ok(Value == Unbinds + 1, "%s %lu: the class library saw %lu unbinds more, expected 1\n", What, Index, Value - Unbinds);
    ReadValue(LIB_SERVICE, L"Held", &Value);
    ok(Value == Held, "%s %lu: the class library holds %lu blocks, expected %lu\n", What, Index, Value, Held);
    return TRUE;
}

START_TEST(WdfClassUnlink)
{
    SC_HANDLE Scm, LibService = NULL, Client = NULL, Anchor = NULL;
    WCHAR LibPath[MAX_PATH], ClientPath[MAX_PATH], AnchorPath[MAX_PATH];
    PWCHAR Slash;
    LONGLONG Before, After;
    DWORD Value;
    ULONG i;
    BOOL Counted;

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
    StringCbCopyW(AnchorPath, sizeof(AnchorPath), LibPath);
    StringCbCopyW(Slash + 1, sizeof(LibPath) - (Slash + 1 - LibPath) * sizeof(WCHAR), L"wdfclassunlink_lib.sys");
    Slash = wcsrchr(ClientPath, L'\\');
    StringCbCopyW(Slash + 1, sizeof(ClientPath) - (Slash + 1 - ClientPath) * sizeof(WCHAR), L"wdfclassunlink_drv.sys");
    Slash = wcsrchr(AnchorPath, L'\\');
    StringCbCopyW(Slash + 1, sizeof(AnchorPath) - (Slash + 1 - AnchorPath) * sizeof(WCHAR), L"wdfclassunlink_anchor.sys");

    DeleteServiceByName(Scm, ANCHOR_SERVICE);
    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, LIB_SERVICE);
    LibService = CreateDriverService(Scm, LIB_SERVICE, LibPath);
    Client = CreateDriverService(Scm, CLIENT_SERVICE, ClientPath);
    Anchor = CreateDriverService(Scm, ANCHOR_SERVICE, AnchorPath);
    if (!LibService || !Client || !Anchor)
        goto Done;

    /* The anchor makes the class and keeps it; the rounds below only add and remove clients */
    if (!StartServiceW(Anchor, 0, NULL))
    {
        ok(0, "start of the first client failed with %lu\n", GetLastError());
        goto Done;
    }
    ok(ReadValue(ANCHOR_SERVICE, L"BindStatus", &Value) && Value == 0, "the first bind returned 0x%08lx\n", Value);

    /* The first round makes what the loader keeps for a client's first start; it is not counted */
    WriteValue(CLIENT_SERVICE, L"Mode", 0);
    if (!Round(Client, "warm-up", 0))
        goto Done;

    Counted = LoaderBlocks(&Before);
    if (!Counted)
        skip(FALSE, "SystemPoolTagInformation is not available\n");

    for (i = 1; i <= ROUNDS; i++)
    {
        if (!Round(Client, "round", i))
            goto Done;
    }

    if (Counted && LoaderBlocks(&After))
    {
        trace("loader pool blocks: %I64d before, %I64d after %d rounds\n", Before, After, ROUNDS);
        ok(After == Before, "the loader holds %I64d blocks more after %d binds and unbinds\n", After - Before, ROUNDS);
    }

    /* The library unbinds first, then the class */
    WriteValue(CLIENT_SERVICE, L"Mode", 1);
    Counted = LoaderBlocks(&Before);
    for (i = 1; i <= MODE1_ROUNDS; i++)
    {
        if (!Round(Client, "library first", i))
            goto Done;
    }
    if (Counted && LoaderBlocks(&After))
    {
        trace("loader pool blocks (library first): %I64d before, %I64d after %d rounds\n", Before, After, MODE1_ROUNDS);
        ok(After == Before, "the loader holds %I64d blocks more after %d rounds with the library first\n",
           After - Before, MODE1_ROUNDS);
    }

    /* Reaching this line is the other half of the test: the machine did not stop */
    ok(1, "the system is still running\n");

Done:
    if (Anchor)
    {
        StopService(Anchor);
        CloseServiceHandle(Anchor);
    }
    if (Client)
        CloseServiceHandle(Client);
    if (LibService)
        CloseServiceHandle(LibService);
    DeleteServiceByName(Scm, ANCHOR_SERVICE);
    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, LIB_SERVICE);
    CloseServiceHandle(Scm);
}
