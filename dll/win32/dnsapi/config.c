/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DnsQueryConfig: the DNS server list, the host names and the primary domain
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The return values, the lengths and the DNS_CONFIG_FLAG_ALLOC convention follow what Windows 10 22H2 gives
 * (measured with a small program; numbers and strings only):
 *  - a query with a NULL buffer returns 0 and the needed length; a buffer that is too small returns
 *    ERROR_MORE_DATA and the needed length; a length counts the terminating NUL of a string;
 *  - with the flag 1 (the data is allocated with LocalAlloc, the pointer is stored in *pBuffer) a length below
 *    the size of a pointer returns ERROR_MORE_DATA and the size of a pointer, otherwise the call succeeds and
 *    gives the real length;
 *  - the server list is an IP4_ARRAY; with an adapter name it is only given for the GUID of an adapter, any
 *    other name returns ERROR_INVALID_PARAMETER;
 *  - the adapter domain, the search list and the adapter info return ERROR_INVALID_PARAMETER, the three
 *    registration settings ERROR_FILE_NOT_FOUND, and a machine without a primary domain ERROR_OUTOFMEMORY for
 *    the primary domain; the length is not changed by these errors.
 */

#include "precomp.h"
#include <iphlpapi.h>

#define CONFIG_PRIMARY_DOMAIN_W 0
#define CONFIG_PRIMARY_DOMAIN_A 1
#define CONFIG_PRIMARY_DOMAIN_UTF8 2
#define CONFIG_ADAPTER_DOMAIN_W 3
#define CONFIG_ADAPTER_DOMAIN_A 4
#define CONFIG_ADAPTER_DOMAIN_UTF8 5
#define CONFIG_DNS_SERVER_LIST 6
#define CONFIG_SEARCH_LIST 7
#define CONFIG_ADAPTER_INFO 8
#define CONFIG_PRIMARY_REGISTRATION 9
#define CONFIG_ADAPTER_REGISTRATION 10
#define CONFIG_REGISTRATION_MAX_COUNT 11
#define CONFIG_HOST_NAME_W 12
#define CONFIG_HOST_NAME_A 13
#define CONFIG_HOST_NAME_UTF8 14
#define CONFIG_FULL_HOST_NAME_W 15
#define CONFIG_FULL_HOST_NAME_A 16
#define CONFIG_FULL_HOST_NAME_UTF8 17

#define CONFIG_FLAG_ALLOC 0x1
#define CONFIG_MAX_SERVERS 64
#define CONFIG_NAME_CHARS 260

/* Gives Size bytes of Data to the caller the way DnsQueryConfig does */
static
DNS_STATUS
ReturnConfigData(
    _In_ DWORD Flag,
    _In_opt_ PVOID pBuffer,
    _Inout_ PDWORD pBufferLength,
    _In_ const VOID *Data,
    _In_ DWORD Size)
{
    PVOID Copy;

    if (Flag & CONFIG_FLAG_ALLOC)
    {
        if (*pBufferLength < sizeof(PVOID))
        {
            *pBufferLength = sizeof(PVOID);
            return ERROR_MORE_DATA;
        }
        if (!pBuffer)
            return ERROR_INVALID_PARAMETER;
        Copy = LocalAlloc(LMEM_FIXED, Size);
        if (!Copy)
            return ERROR_OUTOFMEMORY;
        RtlCopyMemory(Copy, Data, Size);
        *(PVOID *)pBuffer = Copy;
        *pBufferLength = Size;
        return ERROR_SUCCESS;
    }

    if (!pBuffer)
    {
        *pBufferLength = Size;
        return ERROR_SUCCESS;
    }
    if (*pBufferLength < Size)
    {
        *pBufferLength = Size;
        return ERROR_MORE_DATA;
    }
    RtlCopyMemory(pBuffer, Data, Size);
    *pBufferLength = Size;
    return ERROR_SUCCESS;
}

/* A name of the machine as a string of the wanted kind: 0 UTF-16, 1 the ANSI code page, 2 UTF-8 */
static
DNS_STATUS
ReturnConfigName(
    _In_ COMPUTER_NAME_FORMAT NameFormat,
    _In_ UINT Kind,
    _In_ DWORD Flag,
    _In_opt_ PVOID pBuffer,
    _Inout_ PDWORD pBufferLength,
    _In_ BOOL EmptyIsNoMemory)
{
    WCHAR Name[CONFIG_NAME_CHARS];
    CHAR Narrow[4 * CONFIG_NAME_CHARS];
    DWORD Length = RTL_NUMBER_OF(Name);
    INT NarrowLength;

    if (!GetComputerNameExW(NameFormat, Name, &Length))
        return GetLastError();
    if (EmptyIsNoMemory && !Name[0])
        return ERROR_OUTOFMEMORY;

    if (Kind == 0)
        return ReturnConfigData(Flag, pBuffer, pBufferLength, Name, (Length + 1) * sizeof(WCHAR));

    NarrowLength = WideCharToMultiByte(Kind == 2 ? CP_UTF8 : CP_ACP, 0, Name, Length + 1, Narrow, sizeof(Narrow),
                                       NULL, NULL);
    if (NarrowLength <= 0)
        return ERROR_OUTOFMEMORY;
    return ReturnConfigData(Flag, pBuffer, pBufferLength, Narrow, NarrowLength);
}

/* "a.b.c.d" as the address in network byte order */
static
BOOL
ParseServerAddress(
    _In_ PCSTR String,
    _Out_ PDWORD Address)
{
    ULONG Part;
    UINT i, Digits;
    PBYTE Bytes = (PBYTE)Address;

    for (i = 0; i < 4; i++)
    {
        Part = 0;
        for (Digits = 0; *String >= '0' && *String <= '9'; Digits++, String++)
            Part = Part * 10 + (*String - '0');
        if (!Digits || Part > 255)
            return FALSE;
        Bytes[i] = (BYTE)Part;
        if (i < 3)
        {
            if (*String != '.')
                return FALSE;
            String++;
        }
    }
    return *String == 0;
}

/* The IPv4 servers of the machine (GetNetworkParams) */
static
UINT
GetGlobalServers(
    _Out_writes_(CONFIG_MAX_SERVERS) PDWORD Servers)
{
    ULONG Size = 0;
    PFIXED_INFO Info;
    PIP_ADDR_STRING Entry;
    UINT Count = 0;
    DWORD Address;

    GetNetworkParams(NULL, &Size);
    if (!Size)
        return 0;
    Info = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (!Info)
        return 0;
    if (GetNetworkParams(Info, &Size) == ERROR_SUCCESS)
    {
        for (Entry = &Info->DnsServerList; Entry && Count < CONFIG_MAX_SERVERS; Entry = Entry->Next)
        {
            if (ParseServerAddress(Entry->IpAddress.String, &Address) && Address)
                Servers[Count++] = Address;
        }
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
    return Count;
}

/* The IPv4 servers of the adapter with this GUID; ERROR_INVALID_PARAMETER if there is no such adapter */
static
DNS_STATUS
GetAdapterServers(
    _In_ PCWSTR AdapterName,
    _Out_writes_(CONFIG_MAX_SERVERS) PDWORD Servers,
    _Out_ PUINT pCount)
{
    ULONG Size = 0;
    PIP_ADAPTER_ADDRESSES Addresses, Adapter;
    PIP_ADAPTER_DNS_SERVER_ADDRESS Dns;
    WCHAR Guid[64];
    DNS_STATUS Status = ERROR_INVALID_PARAMETER;
    UINT Count = 0;

    *pCount = 0;
    GetAdaptersAddresses(AF_INET,
                         GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                         GAA_FLAG_SKIP_FRIENDLY_NAME,
                         NULL, NULL, &Size);
    if (!Size)
        return ERROR_INVALID_PARAMETER;
    Addresses = RtlAllocateHeap(RtlGetProcessHeap(), 0, Size);
    if (!Addresses)
        return ERROR_OUTOFMEMORY;
    if (GetAdaptersAddresses(AF_INET,
                             GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                             GAA_FLAG_SKIP_FRIENDLY_NAME,
                             NULL, Addresses, &Size) == ERROR_SUCCESS)
    {
        for (Adapter = Addresses; Adapter; Adapter = Adapter->Next)
        {
            if (!Adapter->AdapterName ||
                MultiByteToWideChar(CP_ACP, 0, Adapter->AdapterName, -1, Guid, RTL_NUMBER_OF(Guid)) <= 0 ||
                _wcsicmp(Guid, AdapterName) != 0)
                continue;

            Status = ERROR_SUCCESS;
            for (Dns = Adapter->FirstDnsServerAddress; Dns && Count < CONFIG_MAX_SERVERS; Dns = Dns->Next)
            {
                if (Dns->Address.lpSockaddr && Dns->Address.lpSockaddr->sa_family == AF_INET)
                    Servers[Count++] = ((PSOCKADDR_IN)Dns->Address.lpSockaddr)->sin_addr.S_un.S_addr;
            }
            break;
        }
    }
    RtlFreeHeap(RtlGetProcessHeap(), 0, Addresses);

    /* The adapter is there but the system has no servers of its own for it: the servers of the machine */
    if (Status == ERROR_SUCCESS && !Count)
        Count = GetGlobalServers(Servers);
    *pCount = Count;
    return Status;
}

static
DNS_STATUS
ReturnServerList(
    _In_ DWORD Flag,
    _In_opt_ PCWSTR AdapterName,
    _In_opt_ PVOID pBuffer,
    _Inout_ PDWORD pBufferLength)
{
    DWORD Servers[CONFIG_MAX_SERVERS];
    DWORD Array[1 + CONFIG_MAX_SERVERS];
    UINT Count;
    DNS_STATUS Status;

    if (AdapterName)
    {
        Status = GetAdapterServers(AdapterName, Servers, &Count);
        if (Status != ERROR_SUCCESS)
            return Status;
    }
    else
    {
        Count = GetGlobalServers(Servers);
    }

    /* IP4_ARRAY: the count, then the addresses */
    Array[0] = Count;
    RtlCopyMemory(&Array[1], Servers, Count * sizeof(DWORD));
    return ReturnConfigData(Flag, pBuffer, pBufferLength, Array, (1 + Count) * sizeof(DWORD));
}

DNS_STATUS
WINAPI
DnsQueryConfig(
    _In_ DNS_CONFIG_TYPE Config,
    _In_ DWORD Flag,
    _In_opt_ PWSTR pwsAdapterName,
    _In_opt_ PVOID pReserved,
    _Out_writes_bytes_opt_(*pBufferLength) PVOID pBuffer,
    _Inout_ PDWORD pBufferLength)
{
    if (!pBufferLength)
        return ERROR_INVALID_PARAMETER;

    switch ((ULONG)Config)
    {
        case CONFIG_PRIMARY_DOMAIN_W:
        case CONFIG_PRIMARY_DOMAIN_A:
        case CONFIG_PRIMARY_DOMAIN_UTF8:
            return ReturnConfigName(ComputerNameDnsDomain, (ULONG)Config - CONFIG_PRIMARY_DOMAIN_W, Flag, pBuffer,
                                    pBufferLength, TRUE);

        case CONFIG_DNS_SERVER_LIST:
            return ReturnServerList(Flag, pwsAdapterName, pBuffer, pBufferLength);

        case CONFIG_HOST_NAME_W:
        case CONFIG_HOST_NAME_A:
        case CONFIG_HOST_NAME_UTF8:
            return ReturnConfigName(ComputerNameDnsHostname, (ULONG)Config - CONFIG_HOST_NAME_W, Flag, pBuffer,
                                    pBufferLength, FALSE);

        case CONFIG_FULL_HOST_NAME_W:
        case CONFIG_FULL_HOST_NAME_A:
        case CONFIG_FULL_HOST_NAME_UTF8:
            return ReturnConfigName(ComputerNameDnsFullyQualified, (ULONG)Config - CONFIG_FULL_HOST_NAME_W, Flag,
                                    pBuffer, pBufferLength, FALSE);

        case CONFIG_PRIMARY_REGISTRATION:
        case CONFIG_ADAPTER_REGISTRATION:
        case CONFIG_REGISTRATION_MAX_COUNT:
            return ERROR_FILE_NOT_FOUND;

        case CONFIG_ADAPTER_DOMAIN_W:
        case CONFIG_ADAPTER_DOMAIN_A:
        case CONFIG_ADAPTER_DOMAIN_UTF8:
        case CONFIG_SEARCH_LIST:
        case CONFIG_ADAPTER_INFO:
        default:
            return ERROR_INVALID_PARAMETER;
    }
}
