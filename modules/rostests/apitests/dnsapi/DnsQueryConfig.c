/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DnsQueryConfig: the host names, the server list, the flag that allocates the data, the types
 *              that return an error
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows come from a measurement on Windows 10 22H2 (a program that asked every configuration type with
 * no buffer, a buffer one byte too small, a buffer of the right size and the allocation flag).
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <windns.h>
#include <apitest.h>

#define FLAG_ALLOC 0x1

static
void
CheckString(DNS_CONFIG_TYPE Type, BOOL Wide, BOOL Utf8, PCWSTR Expected)
{
    DWORD Length, Need;
    DNS_STATUS Status;
    BYTE Buffer[1024];
    PVOID Allocated;
    CHAR Narrow[512];
    INT NarrowLength;

    NarrowLength = WideCharToMultiByte(Utf8 ? CP_UTF8 : CP_ACP, 0, Expected, -1, Narrow, sizeof(Narrow), NULL, NULL);
    Need = Wide ? (DWORD)((wcslen(Expected) + 1) * sizeof(WCHAR)) : (DWORD)NarrowLength;

    /* No buffer: success and the length, with the terminating NUL */
    Length = 0;
    Status = DnsQueryConfig(Type, 0, NULL, NULL, NULL, &Length);
    ok(Status == ERROR_SUCCESS, "type %d: size query returned %ld\n", Type, Status);
    ok(Length == Need, "type %d: size query gave %lu, expected %lu\n", Type, Length, Need);

    /* One byte too small */
    memset(Buffer, 0xCC, sizeof(Buffer));
    Length = Need - 1;
    Status = DnsQueryConfig(Type, 0, NULL, NULL, Buffer, &Length);
    ok(Status == ERROR_MORE_DATA, "type %d: short buffer returned %ld\n", Type, Status);
    ok(Length == Need, "type %d: short buffer gave %lu\n", Type, Length);

    /* The right size */
    memset(Buffer, 0xCC, sizeof(Buffer));
    Length = Need;
    Status = DnsQueryConfig(Type, 0, NULL, NULL, Buffer, &Length);
    ok(Status == ERROR_SUCCESS, "type %d: returned %ld\n", Type, Status);
    ok(Length == Need, "type %d: gave %lu\n", Type, Length);
    if (Wide)
        ok(wcscmp((PCWSTR)Buffer, Expected) == 0, "type %d: %ls\n", Type, (PCWSTR)Buffer);
    else
        ok(strcmp((PCSTR)Buffer, Narrow) == 0, "type %d: %s\n", Type, (PCSTR)Buffer);

    /* The flag: a length below the size of a pointer is too small, the size of a pointer is enough */
    Allocated = (PVOID)(ULONG_PTR)0x1234;
    Length = 0;
    Status = DnsQueryConfig(Type, FLAG_ALLOC, NULL, NULL, &Allocated, &Length);
    ok(Status == ERROR_MORE_DATA, "type %d: flag, length 0 returned %ld\n", Type, Status);
    ok(Length == sizeof(PVOID), "type %d: flag, length 0 gave %lu\n", Type, Length);
    ok(Allocated == (PVOID)(ULONG_PTR)0x1234, "type %d: flag, length 0 stored a pointer\n", Type);

    Length = sizeof(PVOID);
    Status = DnsQueryConfig(Type, FLAG_ALLOC, NULL, NULL, &Allocated, &Length);
    ok(Status == ERROR_SUCCESS, "type %d: flag returned %ld\n", Type, Status);
    ok(Length == Need, "type %d: flag gave %lu\n", Type, Length);
    ok(Allocated != (PVOID)(ULONG_PTR)0x1234 && Allocated != NULL, "type %d: flag gave no data\n", Type);
    if (Status == ERROR_SUCCESS && Allocated != (PVOID)(ULONG_PTR)0x1234 && Allocated)
    {
        if (Wide)
            ok(wcscmp((PCWSTR)Allocated, Expected) == 0, "type %d: flag gave %ls\n", Type, (PCWSTR)Allocated);
        else
            ok(strcmp((PCSTR)Allocated, Narrow) == 0, "type %d: flag gave %s\n", Type, (PCSTR)Allocated);
        ok(LocalFree(Allocated) == NULL, "type %d: LocalFree failed\n", Type);
    }
}

static
void
CheckServers(PCWSTR Adapter, const DWORD *Expected, UINT ExpectedCount, const char *What)
{
    DWORD Length, Need = (1 + ExpectedCount) * sizeof(DWORD);
    DNS_STATUS Status;
    DWORD Buffer[64];
    PIP4_ARRAY Allocated = NULL;
    UINT i;

    Length = 0;
    Status = DnsQueryConfig(DnsConfigDnsServerList, 0, (PWSTR)Adapter, NULL, NULL, &Length);
    ok(Status == ERROR_SUCCESS, "%s: size query returned %ld\n", What, Status);
    ok(Length == Need, "%s: size query gave %lu, expected %lu\n", What, Length, Need);

    memset(Buffer, 0xCC, sizeof(Buffer));
    Length = Need - 1;
    Status = DnsQueryConfig(DnsConfigDnsServerList, 0, (PWSTR)Adapter, NULL, Buffer, &Length);
    ok(Status == ERROR_MORE_DATA, "%s: short buffer returned %ld\n", What, Status);
    ok(Length == Need, "%s: short buffer gave %lu\n", What, Length);

    Length = Need;
    Status = DnsQueryConfig(DnsConfigDnsServerList, 0, (PWSTR)Adapter, NULL, Buffer, &Length);
    ok(Status == ERROR_SUCCESS, "%s: returned %ld\n", What, Status);
    ok(Buffer[0] == ExpectedCount, "%s: %lu addresses\n", What, Buffer[0]);
    for (i = 0; i < ExpectedCount && Buffer[0] == ExpectedCount; i++)
        ok(Buffer[1 + i] == Expected[i], "%s: address %u is %08lx, expected %08lx\n", What, i, Buffer[1 + i], Expected[i]);

    Length = 0;
    Status = DnsQueryConfig(DnsConfigDnsServerList, FLAG_ALLOC, (PWSTR)Adapter, NULL, &Allocated, &Length);
    ok(Status == ERROR_MORE_DATA, "%s: flag, length 0 returned %ld\n", What, Status);
    ok(Length == sizeof(PVOID), "%s: flag, length 0 gave %lu\n", What, Length);
    ok(Allocated == NULL, "%s: flag, length 0 stored a pointer\n", What);

    Length = sizeof(PVOID);
    Status = DnsQueryConfig(DnsConfigDnsServerList, FLAG_ALLOC, (PWSTR)Adapter, NULL, &Allocated, &Length);
    ok(Status == ERROR_SUCCESS, "%s: flag returned %ld\n", What, Status);
    ok(Length == Need, "%s: flag gave %lu\n", What, Length);
    ok(Allocated != NULL, "%s: flag gave no data\n", What);
    if (Allocated)
    {
        ok(Allocated->AddrCount == ExpectedCount, "%s: flag gave %lu addresses\n", What, Allocated->AddrCount);
        ok(LocalFree(Allocated) == NULL, "%s: LocalFree failed\n", What);
    }
}

static
void
CheckError(DNS_CONFIG_TYPE Type, PWSTR Adapter, DNS_STATUS Expected)
{
    DWORD Length = 77;
    BYTE Buffer[64];
    PVOID Allocated = NULL;
    DNS_STATUS Status;

    Status = DnsQueryConfig(Type, 0, Adapter, NULL, NULL, &Length);
    /* The server list answers a size query; the others are errors that leave the length alone */
    ok(Status == Expected, "type %d: size query returned %ld, expected %ld\n", Type, Status, Expected);
    ok(Length == 77, "type %d: size query changed the length to %lu\n", Type, Length);

    Length = sizeof(Buffer);
    Status = DnsQueryConfig(Type, 0, Adapter, NULL, Buffer, &Length);
    ok(Status == Expected, "type %d: returned %ld, expected %ld\n", Type, Status, Expected);
    ok(Length == sizeof(Buffer), "type %d: changed the length to %lu\n", Type, Length);

    Length = sizeof(PVOID);
    Status = DnsQueryConfig(Type, FLAG_ALLOC, Adapter, NULL, &Allocated, &Length);
    ok(Status == Expected, "type %d: flag returned %ld, expected %ld\n", Type, Status, Expected);
    ok(Allocated == NULL, "type %d: flag stored a pointer\n", Type);
}

START_TEST(DnsQueryConfig)
{
    WCHAR Name[260];
    DWORD Size, Servers[64], Address;
    UINT Count = 0;
    PFIXED_INFO Info = NULL;
    PIP_ADDR_STRING Entry;
    PIP_ADAPTER_ADDRESSES Addresses = NULL, Adapter;
    ULONG InfoSize = 0, AdapterSize = 0;
    WCHAR Guid[64];
    DWORD Length;
    CHAR Narrow[4];
    DNS_STATUS Status;
    int a, b, c, d;

    /* The host name and the full host name, in the three string kinds */
    Size = RTL_NUMBER_OF(Name);
    ok(GetComputerNameExW(ComputerNameDnsHostname, Name, &Size), "GetComputerNameExW failed\n");
    CheckString(DnsConfigHostName_W, TRUE, FALSE, Name);
    CheckString(DnsConfigHostName_A, FALSE, FALSE, Name);
    CheckString(DnsConfigHostName_UTF8, FALSE, TRUE, Name);
    Size = RTL_NUMBER_OF(Name);
    ok(GetComputerNameExW(ComputerNameDnsFullyQualified, Name, &Size), "GetComputerNameExW failed\n");
    CheckString(DnsConfigFullHostName_W, TRUE, FALSE, Name);
    CheckString(DnsConfigFullHostName_A, FALSE, FALSE, Name);
    CheckString(DnsConfigFullHostName_UTF8, FALSE, TRUE, Name);

    /* The server list of the machine is the one of GetNetworkParams */
    GetNetworkParams(NULL, &InfoSize);
    Info = HeapAlloc(GetProcessHeap(), 0, InfoSize);
    if (Info && GetNetworkParams(Info, &InfoSize) == ERROR_SUCCESS)
    {
        for (Entry = &Info->DnsServerList; Entry && Count < 64; Entry = Entry->Next)
        {
            if (sscanf(Entry->IpAddress.String, "%d.%d.%d.%d", &a, &b, &c, &d) == 4)
            {
                Address = (a & 255) | ((b & 255) << 8) | ((c & 255) << 16) | ((DWORD)(d & 255) << 24);
                if (Address)
                    Servers[Count++] = Address;
            }
        }
    }
    CheckServers(NULL, Servers, Count, "machine");

    /* With the GUID of an adapter the list is given, another name is an invalid parameter */
    GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
                         NULL, NULL, &AdapterSize);
    Addresses = HeapAlloc(GetProcessHeap(), 0, AdapterSize);
    if (Addresses && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST |
                                          GAA_FLAG_SKIP_MULTICAST, NULL, Addresses, &AdapterSize) == ERROR_SUCCESS)
    {
        for (Adapter = Addresses; Adapter; Adapter = Adapter->Next)
        {
            if (Adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
                continue;
            MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1, Guid, RTL_NUMBER_OF(Guid));
            CheckServers(Guid, Servers, Count, "adapter GUID");
            if (Adapter->FriendlyName)
            {
                Length = 0;
                Status = DnsQueryConfig(DnsConfigDnsServerList, 0, Adapter->FriendlyName, NULL, NULL, &Length);
                ok(Status == ERROR_INVALID_PARAMETER, "friendly name returned %ld\n", Status);
            }
            break;
        }
    }
    Length = 0;
    Status = DnsQueryConfig(DnsConfigDnsServerList, 0, L"{00000000-0000-0000-0000-000000000000}", NULL, NULL,
                            &Length);
    ok(Status == ERROR_INVALID_PARAMETER, "unknown adapter returned %ld\n", Status);
    ok(Length == 0, "unknown adapter changed the length to %lu\n", Length);

    /* The types that return an error */
    CheckError(DnsConfigAdapterDomainName_W, NULL, ERROR_INVALID_PARAMETER);
    CheckError(DnsConfigAdapterDomainName_A, NULL, ERROR_INVALID_PARAMETER);
    CheckError(DnsConfigAdapterDomainName_UTF8, NULL, ERROR_INVALID_PARAMETER);
    CheckError(DnsConfigSearchList, NULL, ERROR_INVALID_PARAMETER);
    CheckError(DnsConfigAdapterInfo, NULL, ERROR_INVALID_PARAMETER);
    CheckError(DnsConfigPrimaryHostNameRegistrationEnabled, NULL, ERROR_FILE_NOT_FOUND);
    CheckError(DnsConfigAdapterHostNameRegistrationEnabled, NULL, ERROR_FILE_NOT_FOUND);
    CheckError(DnsConfigAddressRegistrationMaxCount, NULL, ERROR_FILE_NOT_FOUND);

    /* A machine without a primary domain: out of memory; with one, the string (checked like the host name) */
    Size = RTL_NUMBER_OF(Name);
    ok(GetComputerNameExW(ComputerNameDnsDomain, Name, &Size), "GetComputerNameExW failed\n");
    if (!Name[0])
    {
        CheckError(DnsConfigPrimaryDomainName_W, NULL, ERROR_OUTOFMEMORY);
        CheckError(DnsConfigPrimaryDomainName_A, NULL, ERROR_OUTOFMEMORY);
        CheckError(DnsConfigPrimaryDomainName_UTF8, NULL, ERROR_OUTOFMEMORY);
    }
    else
    {
        CheckString(DnsConfigPrimaryDomainName_W, TRUE, FALSE, Name);
        CheckString(DnsConfigPrimaryDomainName_A, FALSE, FALSE, Name);
        CheckString(DnsConfigPrimaryDomainName_UTF8, FALSE, TRUE, Name);
    }
    (void)Narrow;

    HeapFree(GetProcessHeap(), 0, Info);
    HeapFree(GetProcessHeap(), 0, Addresses);
}
