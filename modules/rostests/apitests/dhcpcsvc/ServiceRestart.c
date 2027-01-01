/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DHCP client service can be stopped with a lease and in the middle of asking for one, and gets the
 *              lease again after it was started
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Needs an adapter that has its address from a DHCP server; the row skips without one.
 */

#include <apitest.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <dhcpcsdk.h>
#include <dhcpcapi.h>
#include <winsvc.h>
#include <string.h>

#define LEASE_SECONDS   20
#define SERVICE_SECONDS 15

/* The address of the adapter with the given name, or of the first one with a DHCP lease when the name is empty */
static BOOL
LeaseAddress(CHAR *Name, DWORD NameSize, CHAR *Address, DWORD AddressSize)
{
    PIP_ADAPTER_INFO Info, Cur;
    ULONG Size = 0;
    BOOL Found = FALSE;

    if (GetAdaptersInfo(NULL, &Size) != ERROR_BUFFER_OVERFLOW)
        return FALSE;
    Info = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Info)
        return FALSE;
    if (GetAdaptersInfo(Info, &Size) == NO_ERROR)
    {
        for (Cur = Info; Cur && !Found; Cur = Cur->Next)
        {
            const char *Text = Cur->IpAddressList.IpAddress.String;

            if (!Cur->DhcpEnabled || !strcmp(Text, "0.0.0.0") || !strncmp(Text, "169.254.", 8) ||
                (Name[0] && strcmp(Name, Cur->AdapterName)))
                continue;
            lstrcpynA(Name, Cur->AdapterName, NameSize);
            lstrcpynA(Address, Text, AddressSize);
            Found = TRUE;
        }
    }
    HeapFree(GetProcessHeap(), 0, Info);
    return Found;
}

static BOOL
WaitLease(CHAR *Name, DWORD NameSize, const CHAR *Want)
{
    CHAR Address[32];
    DWORD Try;

    for (Try = 0; Try < LEASE_SECONDS * 10; Try++)
    {
        if (LeaseAddress(Name, NameSize, Address, sizeof(Address)) && !strcmp(Address, Want))
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

static BOOL
WaitService(SC_HANDLE Service, DWORD State)
{
    SERVICE_STATUS Status;
    DWORD Try;

    for (Try = 0; Try < SERVICE_SECONDS * 10; Try++)
    {
        if (QueryServiceStatus(Service, &Status) && Status.dwCurrentState == State)
            return TRUE;
        Sleep(100);
    }
    return FALSE;
}

/* Releases the address and asks for it again. A service that was just started does not know the adapter yet */
static void
Renew(unsigned int Index, WCHAR *Name)
{
    DWORD Error, Try;

    for (Try = 0; Try < SERVICE_SECONDS * 10; Try++)
    {
        Error = DhcpReleaseParameters(Name);
        if (Error != ERROR_FILE_NOT_FOUND)
            break;
        Sleep(100);
    }
    ok(Error == ERROR_SUCCESS, "%u: release: %lu\n", Index, Error);
    Error = DhcpAcquireParameters(Name);
    ok(Error == ERROR_SUCCESS, "%u: acquire: %lu\n", Index, Error);
}

START_TEST(ServiceRestart)
{
    /* How long after the renewal the service is stopped, in ms; -1 when it has the lease */
    static const int StopAfter[] = { -1, 0, 300, 700, -1 };
    CHAR Name[MAX_ADAPTER_NAME_LENGTH + 4] = "", Address[32];
    WCHAR WName[ARRAYSIZE(Name)];
    SC_HANDLE Manager, Service;
    SERVICE_STATUS Status;
    unsigned int i;

    if (!LeaseAddress(Name, sizeof(Name), Address, sizeof(Address)))
    {
        skip("no adapter with a DHCP lease\n");
        return;
    }
    MultiByteToWideChar(CP_ACP, 0, Name, -1, WName, ARRAYSIZE(WName));

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    Service = Manager ? OpenServiceW(Manager, L"Dhcp", SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP) : NULL;
    if (!Service)
    {
        skip("cannot open the service: %lu\n", GetLastError());
        if (Manager)
            CloseServiceHandle(Manager);
        return;
    }

    for (i = 0; i < ARRAYSIZE(StopAfter); i++)
    {
        Renew(i, WName);
        if (StopAfter[i] < 0)
            ok(WaitLease(Name, sizeof(Name), Address), "%u: no lease of %s\n", i, Address);
        else
            Sleep(StopAfter[i]);

        ok(ControlService(Service, SERVICE_CONTROL_STOP, &Status), "%u: stop: %lu\n", i, GetLastError());
        ok(WaitService(Service, SERVICE_STOPPED), "%u: the service did not stop\n", i);
        ok(StartServiceW(Service, 0, NULL), "%u: start: %lu\n", i, GetLastError());
        ok(WaitService(Service, SERVICE_RUNNING), "%u: the service did not start\n", i);
    }

    Renew(i, WName);
    ok(WaitLease(Name, sizeof(Name), Address), "%u: no lease of %s\n", i, Address);

    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
