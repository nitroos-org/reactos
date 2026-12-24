/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the functions that ask the Netlogon service return when it does not run
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 19045, a machine in no domain with the service stopped.
 */

#include <apitest.h>

#include <winsock2.h>
#include <winsvc.h>
#include <lmcons.h>
#include <lmerr.h>
#include <lmaccess.h>
#include <ntsecapi.h>
#include <dsgetdc.h>
#include <dsrole.h>
#include <ndk/rtlfuncs.h>

#define UNTOUCHED ((PVOID)(ULONG_PTR)0x55555555)

NET_API_STATUS WINAPI NetLogonGetTimeServiceParentDomain(LPWSTR ServerName, LPWSTR *DomainName, LPBOOL PdcSameSite);
NTSTATUS WINAPI NetLogonSetServiceBits(LPWSTR ServerName, DWORD ServiceBitsOfInterest, DWORD ServiceBits);

static BOOL InDomain(void)
{
    DSROLE_PRIMARY_DOMAIN_INFO_BASIC *Info = NULL;
    BOOL Result = TRUE;

    if (DsRoleGetPrimaryDomainInformation(NULL, DsRolePrimaryDomainInfoBasic, (PBYTE *)&Info) == ERROR_SUCCESS)
    {
        Result = Info->MachineRole != DsRole_RoleStandaloneWorkstation && Info->MachineRole != DsRole_RoleStandaloneServer;
        DsRoleFreeMemory(Info);
    }
    return Result;
}

static BOOL IsStopped(void)
{
    SC_HANDLE Manager, Service = NULL;
    SERVICE_STATUS Status;
    BOOL Stopped = FALSE;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (Manager)
        Service = OpenServiceW(Manager, L"netlogon", SERVICE_QUERY_STATUS);
    if (Service)
    {
        Stopped = QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_STOPPED;
        CloseServiceHandle(Service);
    }
    if (Manager)
        CloseServiceHandle(Manager);
    return Stopped;
}

START_TEST(NetlogonStopped)
{
    SOCKADDR_IN Address;
    SOCKET_ADDRESS Socket = { (SOCKADDR *)&Address, sizeof(Address) };
    PVOID First, Second;
    ULONG Count;
    BOOL SameSite;
    ULONG Status;

    if (InDomain() || !IsStopped())
    {
        skip("The machine is in a domain, or the Netlogon service is not a stopped service\n");
        return;
    }

    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = 0x0100007f;

    First = UNTOUCHED;
    Status = NetGetAnyDCName(NULL, NULL, (LPBYTE *)&First);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "NetGetAnyDCName: %lu\n", Status);
    ok(First == NULL, "NetGetAnyDCName: answer %p\n", First);

    First = UNTOUCHED;
    Status = NetLogonGetTimeServiceParentDomain(NULL, (LPWSTR *)&First, &SameSite);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "NetLogonGetTimeServiceParentDomain: %lu\n", Status);
    ok(First == NULL, "NetLogonGetTimeServiceParentDomain: answer %p\n", First);

    First = UNTOUCHED;
    Count = 5;
    Status = DsEnumerateDomainTrustsW(NULL, DS_DOMAIN_IN_FOREST | DS_DOMAIN_DIRECT_OUTBOUND | DS_DOMAIN_DIRECT_INBOUND,
                                      (PDS_DOMAIN_TRUSTSW *)&First, &Count);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "DsEnumerateDomainTrustsW: %lu\n", Status);
    ok(First == NULL && Count == 0, "DsEnumerateDomainTrustsW: answer %p, count %lu\n", First, Count);

    if (is_reactos())
    {
        /* not measured on Windows: a caller that wants no answer gets the error too */
        Status = NetLogonGetTimeServiceParentDomain(NULL, NULL, NULL);
        ok(Status != NO_ERROR, "NetLogonGetTimeServiceParentDomain without answers: %lu\n", Status);
        Status = DsEnumerateDomainTrustsW(NULL, DS_DOMAIN_IN_FOREST, NULL, NULL);
        ok(Status != NO_ERROR, "DsEnumerateDomainTrustsW without answers: %lu\n", Status);
    }

    First = UNTOUCHED;
    Status = DsAddressToSiteNamesW(NULL, 1, &Socket, (LPWSTR **)&First);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "DsAddressToSiteNamesW: %lu\n", Status);
    ok(First == NULL, "DsAddressToSiteNamesW: answer %p\n", First);

    First = Second = UNTOUCHED;
    Status = DsAddressToSiteNamesExW(NULL, 1, &Socket, (LPWSTR **)&First, (LPWSTR **)&Second);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "DsAddressToSiteNamesExW: %lu\n", Status);
    ok(First == NULL && Second == NULL, "DsAddressToSiteNamesExW: answers %p and %p\n", First, Second);

    First = UNTOUCHED;
    Count = 5;
    Status = DsGetDcSiteCoverageW(NULL, &Count, (LPWSTR **)&First);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "DsGetDcSiteCoverageW: %lu\n", Status);
    ok(First == NULL && Count == 5, "DsGetDcSiteCoverageW: answer %p, count %lu\n", First, Count);

    First = UNTOUCHED;
    Status = DsGetForestTrustInformationW(NULL, NULL, 0, (PLSA_FOREST_TRUST_INFORMATION *)&First);
    ok(Status == RPC_S_SERVER_UNAVAILABLE, "DsGetForestTrustInformationW: %lu\n", Status);
    ok(First == UNTOUCHED, "DsGetForestTrustInformationW: answer %p\n", First);

    First = UNTOUCHED;
    Status = NetEnumerateTrustedDomains(NULL, (LPWSTR *)&First);
    ok(Status == RPC_NT_SERVER_UNAVAILABLE, "NetEnumerateTrustedDomains: %08lx\n", Status);
    ok(First == UNTOUCHED, "NetEnumerateTrustedDomains: answer %p\n", First);

    Status = NetLogonSetServiceBits(NULL, 0, 0);
    ok(Status == RPC_NT_SERVER_UNAVAILABLE, "NetLogonSetServiceBits: %08lx\n", Status);
}
