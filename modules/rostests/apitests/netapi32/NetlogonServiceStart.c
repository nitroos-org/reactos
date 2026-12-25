/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Netlogon service on a machine in no domain
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 19045: the start succeeds, and then the service is stopped with the exit codes 0.
 */

#include <apitest.h>

#include <winsvc.h>
#include <lmcons.h>
#include <dsrole.h>

START_TEST(NetlogonServiceStart)
{
    DSROLE_PRIMARY_DOMAIN_INFO_BASIC *Info = NULL;
    SC_HANDLE Manager, Service = NULL;
    SERVICE_STATUS Status;
    BOOL Standalone = FALSE;
    int i;

    if (DsRoleGetPrimaryDomainInformation(NULL, DsRolePrimaryDomainInfoBasic, (PBYTE *)&Info) == ERROR_SUCCESS)
    {
        Standalone = Info->MachineRole == DsRole_RoleStandaloneWorkstation || Info->MachineRole == DsRole_RoleStandaloneServer;
        DsRoleFreeMemory(Info);
    }
    if (!Standalone)
    {
        skip("The machine is in a domain\n");
        return;
    }

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (Manager)
        Service = OpenServiceW(Manager, L"netlogon", SERVICE_QUERY_STATUS | SERVICE_START);
    if (!Service)
    {
        skip("The Netlogon service cannot be opened, error %lu\n", GetLastError());
        if (Manager)
            CloseServiceHandle(Manager);
        return;
    }

    memset(&Status, 0, sizeof(Status));
    ok(QueryServiceStatus(Service, &Status), "QueryServiceStatus failed, error %lu\n", GetLastError());
    ok(Status.dwCurrentState == SERVICE_STOPPED, "The service is in state %lu before the start\n", Status.dwCurrentState);
    ok(StartServiceW(Service, 0, NULL), "StartServiceW failed, error %lu\n", GetLastError());
    for (i = 0; i < 100; i++)
    {
        if (!QueryServiceStatus(Service, &Status) || Status.dwCurrentState != SERVICE_START_PENDING)
            break;
        Sleep(100);
    }
    ok(Status.dwCurrentState == SERVICE_STOPPED, "The service is in state %lu after the start\n", Status.dwCurrentState);
    ok(Status.dwWin32ExitCode == NO_ERROR, "Exit code %lu\n", Status.dwWin32ExitCode);
    ok(Status.dwServiceSpecificExitCode == 0, "Service exit code %lu\n", Status.dwServiceSpecificExitCode);

    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}
