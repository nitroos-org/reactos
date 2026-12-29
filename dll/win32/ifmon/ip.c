/*
 * PROJECT:    ReactOS IF Monitor DLL
 * LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:    IP context functions
 * COPYRIGHT:  Copyright 2025 Eric Kohl <eric.kohl@reactos.org>
 */

#include "precomp.h"

#include <guiddef.h>
#include <devguid.h>

#define NDEBUG
#include <debug.h>

#include "guid.h"
#include "resource.h"

#define BUFFER_SIZE        128

#define DISPLAY_ADRESSES   0x1
#define DISPLAY_DNS        0x2

#define SOURCE_UNCHANGED   0
#define SOURCE_STATIC      1
#define SOURCE_DHCP        2

#define GATEWAY_NONE       1

#define REGISTER_NONE      1
#define REGISTER_PRIMARY   2
#define REGISTER_BOTH      3

#define ADDRESS_ALL        1

static FN_HANDLE_CMD IpAddAddress;
static FN_HANDLE_CMD IpAddDns;
static FN_HANDLE_CMD IpDeleteAddress;
static FN_HANDLE_CMD IpDeleteArpCache;
static FN_HANDLE_CMD IpDeleteDns;
static FN_HANDLE_CMD IpSetAddress;
static FN_HANDLE_CMD IpSetDns;
static FN_HANDLE_CMD IpShowAddresses;
static FN_HANDLE_CMD IpShowConfig;
static FN_HANDLE_CMD IpShowDns;
static FN_HANDLE_CMD IpReset;

/* ipv6.c: the parameters of an interface are one implementation for both families */
FN_HANDLE_CMD Ipv4SetInterface;
FN_HANDLE_CMD Ipv4ShowInterface;

static
CMD_ENTRY
IpAddCommands[] = 
{
    {L"address", IpAddAddress, IDS_HLP_IP_ADD_ADDRESS, IDS_HLP_IP_ADD_ADDRESS_EX, 0},
    {L"dns", IpAddDns, IDS_HLP_IP_ADD_DNS, IDS_HLP_IP_ADD_DNS_EX, 0}
};

static
CMD_ENTRY
IpDeleteCommands[] = 
{
    {L"address", IpDeleteAddress, IDS_HLP_IP_DELETE_ADDRESS, IDS_HLP_IP_DELETE_ADDRESS_EX, 0},
    {L"arpcache", IpDeleteArpCache, IDS_HLP_IP_DELETE_ARPCACHE, IDS_HLP_IP_DELETE_ARPCACHE_EX, 0},
    {L"dns", IpDeleteDns, IDS_HLP_IP_DELETE_DNS, IDS_HLP_IP_DELETE_DNS_EX, 0}
};

static
CMD_ENTRY
IpSetCommands[] = 
{
    {L"address", IpSetAddress, IDS_HLP_IP_SET_ADDRESS, IDS_HLP_IP_SET_ADDRESS_EX, 0},
    {L"dns", IpSetDns, IDS_HLP_IP_SET_DNS, IDS_HLP_IP_SET_DNS_EX, 0},
    {L"interface", Ipv4SetInterface, IDS_HLP_IP_SET_INTERFACE, IDS_HLP_IP_SET_INTERFACE_EX, 0}
};

static
CMD_ENTRY
IpShowCommands[] = 
{
    {L"addresses", IpShowAddresses, IDS_HLP_IP_SHOW_ADDRESSES, IDS_HLP_IP_SHOW_ADDRESSES_EX, 0},
    {L"config", IpShowConfig, IDS_HLP_IP_SHOW_CONFIG, IDS_HLP_IP_SHOW_CONFIG_EX, 0},
    {L"dns", IpShowDns, IDS_HLP_IP_SHOW_DNS, IDS_HLP_IP_SHOW_DNS_EX, 0},
    {L"interface", Ipv4ShowInterface, IDS_HLP_IP_SHOW_INTERFACE, IDS_HLP_IP_SHOW_INTERFACE_EX, 0}
};

static
CMD_GROUP_ENTRY
IpGroups[] = 
{
    {L"add", IDS_HLP_IP_ADD, sizeof(IpAddCommands) / sizeof(CMD_ENTRY), 0, IpAddCommands, NULL},
    {L"delete", IDS_HLP_IP_DELETE, sizeof(IpDeleteCommands) / sizeof(CMD_ENTRY), 0, IpDeleteCommands, NULL},
    {L"set", IDS_HLP_IP_SET, sizeof(IpSetCommands) / sizeof(CMD_ENTRY), 0, IpSetCommands, NULL},
    {L"show", IDS_HLP_IP_SHOW, sizeof(IpShowCommands) / sizeof(CMD_ENTRY), 0, IpShowCommands, NULL},
};

static
CMD_ENTRY
IpTopCommands[] = 
{
    {L"reset", IpReset, IDS_HLP_IP_RESET, IDS_HLP_IP_RESET_EX, 0}
};


static
HRESULT
GetInterfaceProperties(
    GUID *InterfaceGuid,
    PTCPIP_PROPERTIES *ppProperties)
{
    INetCfg *pNetCfg = NULL;
    INetCfgLock *pNetCfgLock = NULL;
    INetCfgClass *pNetCfgClass = NULL;
    INetCfgComponent *pTcpipComponent = NULL;
    INetCfgComponentPrivate *pTcpipComponentPrivate = NULL;
    ITcpipProperties *pTcpipProperties = NULL;

    BOOL fWriteLocked = FALSE, fInitialized = FALSE;
    HRESULT hr;

    DPRINT("GetInterfaceProperties()\n");

    hr = CoInitialize(NULL);
    if (hr != S_OK)
    {
        DPRINT1("CoInitialize failed\n");
        goto exit;
    }

    hr = CoCreateInstance(&CLSID_CNetCfg,
                          NULL,
                          CLSCTX_INPROC_SERVER,
                          &IID_INetCfg,
                          (PVOID*)&pNetCfg);
    if (hr != S_OK)
    {
        DPRINT1("CoCreateInstance failed\n");
        goto exit;
    }

    /* Acquire the write-lock */
    hr = INetCfg_QueryInterface(pNetCfg,
                                &IID_INetCfgLock,
                                (PVOID*)&pNetCfgLock);
    if (hr != S_OK)
    {
        DPRINT1("QueryInterface failed\n");
        goto exit;
    }

    hr = INetCfgLock_AcquireWriteLock(pNetCfgLock, 5000,
                                      L"NetSh",
                                      NULL);
    if (hr != S_OK)
    {
        DPRINT1("AcquireWriteLock failed\n");
        /* S_FALSE: another process holds the lock. There are no properties then, which is a failure here */
        if (hr == S_FALSE)
            hr = NETCFG_E_NO_WRITE_LOCK;
        goto exit;
    }

    fWriteLocked = TRUE;

    /* Initialize the network configuration */
    hr = INetCfg_Initialize(pNetCfg, NULL);
    if (hr != S_OK)
    {
        DPRINT1("Initialize failed\n");
        goto exit;
    }

    fInitialized = TRUE;

    GUID ClassGuid = GUID_DEVCLASS_NETTRANS;
    hr = INetCfg_QueryNetCfgClass(pNetCfg, &ClassGuid, &IID_INetCfgClass, (PVOID*)&pNetCfgClass);
    if (hr != S_OK)
    {
        DPRINT1("INetCfg_QueryNetCfgClass failed!\n");
        goto exit;
    }

    hr = INetCfgClass_FindComponent(pNetCfgClass, L"MS_TCPIP", &pTcpipComponent);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgClass_FindComponent failed\n");
        goto exit;
    }

    hr = INetCfgComponent_QueryInterface(pTcpipComponent, &IID_INetCfgComponentPrivate, (PVOID*)&pTcpipComponentPrivate);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgComponent_QueryInterface failed\n");
        goto exit;
    }

    hr = INetCfgComponentPrivate_Unknown1(pTcpipComponentPrivate, &IID_ITcpipProperties, (PVOID*)&pTcpipProperties);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgComponentPrivate_Unknown1 failed\n");
        goto exit;
    }

    PTCPIP_PROPERTIES pInfo = NULL;
    hr = ITcpipProperties_Unknown1(pTcpipProperties, InterfaceGuid, &pInfo);
    if (hr != S_OK)
    {
        DPRINT1("ITcpipProperties_Unknown1 failed\n");
    }
    else
    {
        DPRINT("pInfo: %p\n", pInfo);
        DPRINT("dwDhcp: %lx\n", pInfo->dwDhcp);
        DPRINT("IpAddress: %p\n", pInfo->pszIpAddress);
        DPRINT("IpAddress: %S\n", pInfo->pszIpAddress);
        DPRINT("SubnetMask: %p\n", pInfo->pszSubnetMask);
        DPRINT("SubnetMask: %S\n", pInfo->pszSubnetMask);
        DPRINT("Parameters: %p\n", pInfo->pszParameters);
        DPRINT("Parameters: %S\n", pInfo->pszParameters);

        *ppProperties = pInfo;
    }

    DPRINT("Done!\n");
exit:
    if (pTcpipProperties)
        ITcpipProperties_Release(pTcpipProperties);

    if (pTcpipComponentPrivate)
        INetCfgComponentPrivate_Release(pTcpipComponentPrivate);

    if (pTcpipComponent != NULL)
        INetCfgComponent_Release(pTcpipComponent);

    if (pNetCfgClass != NULL)
        INetCfgClass_Release(pNetCfgClass);

    if (fInitialized)
        INetCfg_Uninitialize(pNetCfg);

    if (fWriteLocked)
        INetCfgLock_ReleaseWriteLock(pNetCfgLock);

    if (pNetCfgLock != NULL)
        INetCfgLock_Release(pNetCfgLock);

    if (pNetCfg != NULL)
        INetCfg_Release(pNetCfg);

    CoUninitialize();

    DPRINT("GetInterfaceProperties() done!\n");

    return hr;
}


static
HRESULT
SetInterfaceProperties(
    GUID *InterfaceGuid,
    PTCPIP_PROPERTIES pProperties)
{
    INetCfg *pNetCfg = NULL;
    INetCfgLock *pNetCfgLock = NULL;
    INetCfgClass *pNetCfgClass = NULL;
    INetCfgComponent *pTcpipComponent = NULL;
    INetCfgComponentPrivate *pTcpipComponentPrivate = NULL;
    ITcpipProperties *pTcpipProperties = NULL;

    BOOL fWriteLocked = FALSE, fInitialized = FALSE;
    HRESULT hr;

    DPRINT("SetInterfaceProperties()\n");

    DPRINT("dwDhcp: %lx\n", pProperties->dwDhcp);
    DPRINT("IpAddress: %S\n", pProperties->pszIpAddress);
    DPRINT("SubnetMask: %S\n", pProperties->pszSubnetMask);
    DPRINT("Parameters: %S\n", pProperties->pszParameters);

    hr = CoInitialize(NULL);
    if (hr != S_OK)
    {
        DPRINT1("CoInitialize failed\n");
        goto exit;
    }

    hr = CoCreateInstance(&CLSID_CNetCfg,
                          NULL,
                          CLSCTX_INPROC_SERVER,
                          &IID_INetCfg,
                          (PVOID*)&pNetCfg);
    if (hr != S_OK)
    {
        DPRINT1("CoCreateInstance failed\n");
        goto exit;
    }

    /* Acquire the write-lock */
    hr = INetCfg_QueryInterface(pNetCfg,
                                &IID_INetCfgLock,
                                (PVOID*)&pNetCfgLock);
    if (hr != S_OK)
    {
        DPRINT1("QueryInterface failed\n");
        goto exit;
    }

    hr = INetCfgLock_AcquireWriteLock(pNetCfgLock, 5000,
                                      L"NetSh",
                                      NULL);
    if (hr != S_OK)
    {
        DPRINT1("AcquireWriteLock failed\n");
        goto exit;
    }

    fWriteLocked = TRUE;

    /* Initialize the network configuration */
    hr = INetCfg_Initialize(pNetCfg, NULL);
    if (hr != S_OK)
    {
        DPRINT1("Initialize failed\n");
        goto exit;
    }

    fInitialized = TRUE;

    GUID ClassGuid = GUID_DEVCLASS_NETTRANS;
    hr = INetCfg_QueryNetCfgClass(pNetCfg, &ClassGuid, &IID_INetCfgClass, (PVOID*)&pNetCfgClass);
    if (hr != S_OK)
    {
        DPRINT1("INetCfg_QueryNetCfgClass failed!\n");
        goto exit;
    }

    hr = INetCfgClass_FindComponent(pNetCfgClass, L"MS_TCPIP", &pTcpipComponent);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgClass_FindComponent failed\n");
        goto exit;
    }

    hr = INetCfgComponent_QueryInterface(pTcpipComponent, &IID_INetCfgComponentPrivate, (PVOID*)&pTcpipComponentPrivate);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgComponent_QueryInterface failed\n");
        goto exit;
    }

    hr = INetCfgComponentPrivate_Unknown1(pTcpipComponentPrivate, &IID_ITcpipProperties, (PVOID*)&pTcpipProperties);
    if (hr != S_OK)
    {
        DPRINT1("INetCfgComponentPrivate_Unknown1 failed\n");
        goto exit;
    }

    hr = ITcpipProperties_Unknown2(pTcpipProperties, InterfaceGuid, pProperties);
    if (hr != S_OK)
    {
        DPRINT1("ITcpipProperties_Unknown2 failed\n");
        goto exit;
    }

    hr = INetCfg_Apply(pNetCfg);
    if (hr != S_OK)
    {
        DPRINT1("INetCfg_Apply failed\n");
    }

    DPRINT("Done!\n");
exit:
    if (pTcpipProperties)
        ITcpipProperties_Release(pTcpipProperties);

    if (pTcpipComponentPrivate)
        INetCfgComponentPrivate_Release(pTcpipComponentPrivate);

    if (pTcpipComponent != NULL)
        INetCfgComponent_Release(pTcpipComponent);

    if (pNetCfgClass != NULL)
        INetCfgClass_Release(pNetCfgClass);

    if (fInitialized)
        INetCfg_Uninitialize(pNetCfg);

    if (fWriteLocked)
        INetCfgLock_ReleaseWriteLock(pNetCfgLock);

    if (pNetCfgLock != NULL)
        INetCfgLock_Release(pNetCfgLock);

    if (pNetCfg != NULL)
        INetCfg_Release(pNetCfg);

    CoUninitialize();

    DPRINT("SetInterfaceProperties() done!\n");

    return hr;
}


static
PWSTR
ExtractParameterValue(
    PWSTR pszParameters,
    PWSTR pszParameter)
{
    PWSTR pToken, pStart, pEnd, pBuffer;
    SIZE_T length;

    pToken = wcsstr(pszParameters, pszParameter);
    if (pToken == NULL)
        return NULL;

    pStart = wcschr(pToken, L'=');
    if (pStart == NULL)
        return NULL;

    pStart++;
    pEnd = wcschr(pStart, L';');
    if (pEnd == NULL)
        length = wcslen(pStart);
    else
        length = pEnd - pStart;

    if (length == 0)
        return NULL;

    pBuffer = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (length + 1) * sizeof(WCHAR));
    if (pBuffer)
    {
        CopyMemory(pBuffer, pStart, length * sizeof(WCHAR));
    }

    return pBuffer;
}


static
BOOL
AppendParameterValue(
    PWSTR pszParameters,
    PWSTR pszParameter,
    PWSTR pszValue)
{
    PWSTR pToken, pStart, pEnd;

    pToken = wcsstr(pszParameters, pszParameter);
    if (pToken == NULL)
        return FALSE;

    pStart = wcschr(pToken, L';');
    if (pStart == NULL)
        return FALSE;

    /* The first value of an empty list needs no separator */
    if (*(pStart - 1) == L'=')
    {
        pEnd = pStart + wcslen(pszValue);
        MoveMemory(pEnd, pStart, (wcslen(pStart) + 1) * sizeof(WCHAR));
    }
    else
    {
        pEnd = pStart + wcslen(pszValue) + 1;
        MoveMemory(pEnd, pStart, (wcslen(pStart) + 1) * sizeof(WCHAR));

        *pStart = L',';
        pStart++;
    }
    CopyMemory(pStart, pszValue, wcslen(pszValue) * sizeof(WCHAR));

    return TRUE;
}

static
BOOL
DeleteParameterValue(
    PWSTR pszParameters,
    PWSTR pszParameter,
    PWSTR pszValue)
{
    PWSTR pToken, pStart, pEnd, pValStart, pValEnd;

    pToken = wcsstr(pszParameters, pszParameter);
    if (pToken == NULL)
        return FALSE;

    pEnd = wcschr(pToken, L';');
    if (pEnd == NULL)
        return FALSE;

    pStart = pToken + wcslen(pszParameter) + 1;
    if (pStart == pEnd)
        return TRUE;

    if (pszValue == NULL)
    {
        MoveMemory(pStart, pEnd, (wcslen(pEnd) + 1) * sizeof(WCHAR));
    }
    else
    {
        pValStart = wcsstr(pStart, pszValue);
        if ((pValStart >= pStart) & (pValStart < pEnd))
        {
            pValEnd = pValStart + wcslen(pszValue);
            if (*pValEnd == L',')
                pValEnd++;
            else if ((*pValEnd == L';') && (*(pValStart - 1) == L','))
                pValStart--;
            MoveMemory(pValStart, pValEnd, (wcslen(pValEnd) + 1) * sizeof(WCHAR));
        }
        else
        {
            return FALSE;
        }
    }

    return TRUE;
}

/* netcfgx gets an argument as it was typed, inside a string of "Key=value;" entries. After the address or the
   number at its start only what a list of addresses or a prefix length is written with may follow */
static
BOOL
HasOtherText(
    PCWSTR pszRest)
{
    return pszRest[wcsspn(pszRest, L"0123456789.,/ ")] != UNICODE_NULL;
}

/* The address is one of the comma separated addresses of the list */
static
BOOL
AddressInList(
    PCWSTR pszList,
    PCWSTR pszAddress)
{
    IN_ADDR Wanted, Listed;
    PCWSTR Term;
    WCHAR Buffer[32];
    PCWSTR pStart = pszList, pEnd;
    SIZE_T Length;

    if (pszList == NULL || RtlIpv4StringToAddressW(pszAddress, TRUE, &Term, &Wanted) != 0)
        return FALSE;

    while (*pStart)
    {
        pEnd = wcschr(pStart, L',');
        Length = pEnd ? (SIZE_T)(pEnd - pStart) : wcslen(pStart);
        if (Length > 0 && Length < ARRAYSIZE(Buffer))
        {
            RtlCopyMemory(Buffer, pStart, Length * sizeof(WCHAR));
            Buffer[Length] = UNICODE_NULL;
            if (RtlIpv4StringToAddressW(Buffer, TRUE, &Term, &Listed) == 0 && Listed.S_un.S_addr == Wanted.S_un.S_addr)
                return TRUE;
        }
        if (pEnd == NULL)
            break;
        pStart = pEnd + 1;
    }
    return FALSE;
}

static
DWORD
WINAPI
IpAddAddress(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE},
                          {L"mask", NS_REQ_ZERO, FALSE},
                          {L"gateway", NS_REQ_ZERO, FALSE},
                          {L"gwmetric", NS_REQ_ZERO, FALSE}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i;
    BOOL bHaveName = FALSE, bHaveAddress = FALSE, bHaveMask = FALSE,
         bHaveGateway = FALSE, bHaveMetric = FALSE;
    IN_ADDR Address, Mask, Gateway;
    PWSTR pszName = NULL, pszAddress = NULL, pszMask = NULL, pszGateway = NULL, pszGwMetric = NULL;
    PWSTR pszNewIpAddress = NULL, pszNewSubnetMask = NULL, pszNewParameters = NULL;
    DWORD dwMetric, dwLength;
    PCWSTR Term;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("IpAddAddress()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT1("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* addr */
                DPRINT("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Address);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("IP Address: %u.%u.%u.%u\n",
                       Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                pszAddress = argv[i + dwCurrentIndex];
                DPRINT("IP Address: %S\n", pszAddress);
                bHaveAddress = TRUE;
                break;

            case 2: /* mask */
                DPRINT("Tag: mask (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Mask);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("Subnet Mask: %u.%u.%u.%u\n",
                       Mask.S_un.S_un_b.s_b1, Mask.S_un.S_un_b.s_b2, Mask.S_un.S_un_b.s_b3, Mask.S_un.S_un_b.s_b4);
                pszMask = argv[i + dwCurrentIndex];
                DPRINT("Subnat Mask: %S\n", pszMask);
                bHaveMask = TRUE;
                break;

            case 3: /* gateway */
                DPRINT("Tag: gateway (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Gateway);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszGateway = argv[i + dwCurrentIndex];
                DPRINT("Gateway: %u.%u.%u.%u\n",
                       Gateway.S_un.S_un_b.s_b1, Gateway.S_un.S_un_b.s_b2, Gateway.S_un.S_un_b.s_b3, Gateway.S_un.S_un_b.s_b4);
                bHaveGateway = TRUE;
                break;

            case 4: /* gwmetric */
                DPRINT("Tag: gwmetric (%S)\n", argv[i + dwCurrentIndex]);
                dwMetric = wcstoul(argv[i + dwCurrentIndex],
                                   (wchar_t**)&Term,
                                   10);
                if (dwMetric > 9999 || HasOtherText(Term))
                {
                    dwError = ERROR_INVALID_PARAMETER;
                    break;
                }
                pszGwMetric = argv[i + dwCurrentIndex];
                DPRINT("Metric: %lu\n", dwMetric);
                bHaveMetric = TRUE;
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The interface name is mandatory */
    if (bHaveName == FALSE)
        return ERROR_INVALID_SYNTAX;

    /* We need address and mask, or none of them */
    if ((bHaveAddress && !bHaveMask) ||
        (!bHaveAddress && bHaveMask))
        return ERROR_INVALID_SYNTAX;

    /* A metric needs a gateway; the gateway metric is optional (0 = automatic) */
    if (bHaveMetric && !bHaveGateway)
        return ERROR_INVALID_SYNTAX;

    if (bHaveGateway && !bHaveMetric)
        pszGwMetric = L"0";

    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    if (pszAddress && pszMask)
    {
        if (pProperties->dwDhcp)
        {
            PrintMessageFromModule(hDllInstance,
                                   IDS_ERROR_ADD_DHCP_ADDRESS);
            dwError = ERROR_SUPPRESS_OUTPUT;
            goto done;
        }

        if (AddressInList(pProperties->pszIpAddress, pszAddress))
        {
            PrintMessageFromModule(hDllInstance,
                                   IDS_ERROR_ADDRESS_EXISTS,
                                   pszAddress);
            dwError = ERROR_SUPPRESS_OUTPUT;
            goto done;
        }

        dwLength = wcslen(pProperties->pszIpAddress) + wcslen(pszAddress) + 2;
        pszNewIpAddress = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewIpAddress == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewIpAddress, pProperties->pszIpAddress);
        wcscat(pszNewIpAddress, L",");
        wcscat(pszNewIpAddress, pszAddress);

        dwLength = wcslen(pProperties->pszSubnetMask) + wcslen(pszMask) + 2;
        pszNewSubnetMask = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewSubnetMask == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewSubnetMask, pProperties->pszSubnetMask);
        wcscat(pszNewSubnetMask, L",");
        wcscat(pszNewSubnetMask, pszMask);
    }

    if (pszGateway && pszGwMetric)
    {
        dwLength = wcslen(pProperties->pszParameters) +
                   wcslen(pszGateway) + wcslen(pszGwMetric) + 3;

        pszNewParameters = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewParameters == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewParameters, pProperties->pszParameters);
        AppendParameterValue(pszNewParameters, L"DefGw", pszGateway);
        AppendParameterValue(pszNewParameters, L"GwMetric", pszGwMetric);
    }

    NewProperties.dwDhcp = 0;
    NewProperties.pszIpAddress = pszNewIpAddress ? pszNewIpAddress : pProperties->pszIpAddress;
    NewProperties.pszSubnetMask = pszNewSubnetMask ? pszNewSubnetMask : pProperties->pszSubnetMask;
    NewProperties.pszParameters = pszNewParameters ? pszNewParameters : pProperties->pszParameters;

    hr = SetInterfaceProperties(&InterfaceGUID, &NewProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_SET_PROPERTIES,
                               pszName);
        dwError = ERROR_SUPPRESS_OUTPUT;
    }

done:
    if (pszNewIpAddress)
        HeapFree(GetProcessHeap(), 0, pszNewIpAddress);

    if (pszNewSubnetMask)
        HeapFree(GetProcessHeap(), 0, pszNewSubnetMask);

    if (pszNewParameters)
        HeapFree(GetProcessHeap(), 0, pszNewParameters);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    DPRINT("IpAddAddress() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpAddDns(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE},
                          {L"index", NS_REQ_ZERO, FALSE}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i;
    BOOL bHaveName = FALSE, bHaveAddress = FALSE/*, bHaveIndex = FALSE*/;
    IN_ADDR Address;
    PWSTR pszName = NULL, pszAddress = NULL;
    PWSTR pszNewParameters = NULL;
    DWORD dwIndex, dwLength;
    PCWSTR Term;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT1("IpAddDns()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT1("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT1("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT1("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT1("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* addr */
                DPRINT1("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Address);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT1("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT1("IP Address: %u.%u.%u.%u\n",
                       Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                pszAddress = argv[i + dwCurrentIndex];
                DPRINT1("IP Address: %S\n", pszAddress);
                bHaveAddress = TRUE;
                break;

            case 2: /* index */
                DPRINT1("Tag: index (%S)\n", argv[i + dwCurrentIndex]);
                dwIndex = wcstoul(argv[i + dwCurrentIndex],
                                  (wchar_t**)&Term,
                                  10);
                if ((dwIndex == 0) || (dwIndex > 999))
                {
                    dwError = ERROR_INVALID_PARAMETER;
                    break;
                }
                DPRINT1("Index: %lu\n", dwIndex);
//                bHaveIndex = TRUE;
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The interface name is mandatory */
    if (bHaveName == FALSE)
        return ERROR_INVALID_SYNTAX;

    /* The address is mandatory */
    if (!bHaveAddress)
        return ERROR_INVALID_SYNTAX;

    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    dwLength = wcslen(pProperties->pszParameters) + wcslen(pszAddress) + 2;

    pszNewParameters = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
    if (pszNewParameters == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    wcscpy(pszNewParameters, pProperties->pszParameters);
    AppendParameterValue(pszNewParameters, L"DNS", pszAddress);

    /* The DNS list does not change how the address is configured */
    NewProperties.dwDhcp = pProperties->dwDhcp;
    NewProperties.pszIpAddress = pProperties->pszIpAddress;
    NewProperties.pszSubnetMask = pProperties->pszSubnetMask;
    NewProperties.pszParameters = pszNewParameters;

    SetInterfaceProperties(&InterfaceGUID, &NewProperties);

done:
    if (pszNewParameters)
        HeapFree(GetProcessHeap(), 0, pszNewParameters);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    DPRINT("IpAddDns() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpDeleteAddress(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE},
                          {L"gateway", NS_REQ_ZERO, FALSE}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i;
    BOOL bHaveName = FALSE, bHaveAddress = FALSE, bHaveGateway = FALSE;
    IN_ADDR Address, Gateway;
    PWSTR pszName = NULL, pszAddress = NULL, pszGateway = NULL;
    PWSTR pszNewIpAddress = NULL, pszNewSubnetMask = NULL, pszNewParameters = NULL;
//    DWORD dwLength;
    PCWSTR Term;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("IpDeleteAddress()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT1("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* addr */
                DPRINT("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Address);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("IP Address: %u.%u.%u.%u\n",
                       Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                pszAddress = argv[i + dwCurrentIndex];
                DPRINT("IP Address: %S\n", pszAddress);
                bHaveAddress = TRUE;
                break;

            case 2: /* gateway */
                DPRINT("Tag: gateway (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Gateway);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszGateway = argv[i + dwCurrentIndex];
                DPRINT("Gateway: %u.%u.%u.%u\n",
                       Gateway.S_un.S_un_b.s_b1, Gateway.S_un.S_un_b.s_b2, Gateway.S_un.S_un_b.s_b3, Gateway.S_un.S_un_b.s_b4);
                bHaveGateway = TRUE;
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The interface name is mandatory */
    if (bHaveName == FALSE)
        return ERROR_INVALID_SYNTAX;

    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    if (bHaveAddress && pszAddress)
    {
        if (pProperties->dwDhcp)
        {
            PrintMessageFromModule(hDllInstance,
                                   IDS_ERROR_DELETE_DHCP_ADDRESS);
            return ERROR_SUPPRESS_OUTPUT;
        }
#if 0
        dwLength = wcslen(pProperties->pszIpAddress) + 1;
        pszNewIpAddress = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewIpAddress == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewIpAddress, pProperties->pszIpAddress);
        /* TODO */

        dwLength = wcslen(pProperties->pszSubnetMask) + 1;
        pszNewSubnetMask = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewSubnetMask == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewSubnetMask, pProperties->pszSubnetMask);
        /* TODO */
#endif
    }

    if (bHaveGateway && pszGateway)
    {
#if 0
        dwLength = wcslen(pProperties->pszParameters) + 1;

        pszNewParameters = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
        if (pszNewParameters == NULL)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
            goto done;
        }

        wcscpy(pszNewParameters, pProperties->pszParameters);
        /* TODO */
#endif
    }

    NewProperties.dwDhcp = 0;
    NewProperties.pszIpAddress = pszNewIpAddress ? pszNewIpAddress : pProperties->pszIpAddress;
    NewProperties.pszSubnetMask = pszNewSubnetMask ? pszNewSubnetMask : pProperties->pszSubnetMask;
    NewProperties.pszParameters = pszNewParameters ? pszNewParameters : pProperties->pszParameters;

    SetInterfaceProperties(&InterfaceGUID, &NewProperties);

//done:
    if (pszNewIpAddress)
        HeapFree(GetProcessHeap(), 0, pszNewIpAddress);

    if (pszNewSubnetMask)
        HeapFree(GetProcessHeap(), 0, pszNewSubnetMask);

    if (pszNewParameters)
        HeapFree(GetProcessHeap(), 0, pszNewParameters);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    DPRINT("IpDeleteAddress() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpDeleteArpCache(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD dwCount = 0, i;
    PWSTR pszName = NULL;
    IP_INTERFACE_NAME_INFO *pTable = NULL;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("IpDeleteArpCache()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = NhpAllocateAndGetInterfaceInfoFromStack(&pTable,
                                                      &dwCount,
                                                      FALSE,
                                                      GetProcessHeap(),
                                                      0);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("NhpAllocateAndGetInterfaceInfoFromStack() failed (Error %lu)\n", dwError);
        return dwError;
    }

    DPRINT("\nEntries: %lu\n", dwCount);

    for (i = 0; i < dwCount; i++)
    {
        DPRINT("\nEntry %lu\n", i);
        DPRINT("Index: %lu\n", pTable[i].Index);
        DPRINT("MediaType: %lu\n", pTable[i].MediaType);
        DPRINT("ConnectionType: %u\n", pTable[i].ConnectionType);
        DPRINT("AccessType: %u\n", pTable[i].AccessType);
        DPRINT("DeviceGuid: %08lx\n", pTable[i].DeviceGuid.Data1);
        DPRINT("InterfaceGuid: %08lx\n", pTable[i].InterfaceGuid.Data1);

        if ((pszName == NULL) || (memcmp(&pTable[i].DeviceGuid, &InterfaceGUID, sizeof(GUID)) == 0))
        {
            DPRINT("Delete ARP cache for %S (Index: %u)\n", pszName, pTable[i].Index);
            FlushIpNetTable(pTable[i].Index); /* Windows XP uses FlushIpNetTableFromStack() */
        }
    }

    if (pTable)
        HeapFree(GetProcessHeap(), 0, pTable);

    DPRINT("IpDeleteArpCache() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpDeleteDns(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE}};
    TOKEN_VALUE ptvAddress[] = {{L"all", ADDRESS_ALL}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i;
    BOOL bHaveName = FALSE, bHaveAddress = FALSE;
    IN_ADDR Address;
    PWSTR pszName = NULL, pszAddress = NULL;
    PWSTR pszNewParameters = NULL;
    DWORD dwAddress, dwLength;
    PCWSTR Term;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT1("IpDeleteDns()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT1("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT1("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT1("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT1("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* addr */
                DPRINT1("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvAddress),
                                       ptvAddress,
                                       &dwAddress);
                if (dwError == ERROR_SUCCESS)
                {
                    pszAddress = NULL;
                }
                else
                {
                    dwError = ERROR_SUCCESS;
                    Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                     TRUE,
                                                     &Term,
                                                     &Address);
                    if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                    {
                        DPRINT1("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                        PrintMessageFromModule(hDllInstance,
                                               IDS_ERROR_BAD_VALUE,
                                               argv[i + dwCurrentIndex],
                                               pttTags[pdwTagType[i]].pwszTag);
                        dwError = ERROR_SUPPRESS_OUTPUT;
                        break;
                    }

                    DPRINT1("IP Address: %u.%u.%u.%u\n",
                           Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                    pszAddress = argv[i + dwCurrentIndex];
                    DPRINT1("IP Address: %S\n", pszAddress);
                }
                bHaveAddress = TRUE;
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The interface name is mandatory */
    if (bHaveName == FALSE)
        return ERROR_INVALID_SYNTAX;

    /* The address is mandatory */
    if (!bHaveAddress)
        return ERROR_INVALID_SYNTAX;

    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    dwLength = wcslen(pProperties->pszParameters) + 1;

    pszNewParameters = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, dwLength * sizeof(WCHAR));
    if (pszNewParameters == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    wcscpy(pszNewParameters, pProperties->pszParameters);
    DeleteParameterValue(pszNewParameters, L"DNS", pszAddress);

    NewProperties.dwDhcp = pProperties->dwDhcp;
    NewProperties.pszIpAddress = pProperties->pszIpAddress;
    NewProperties.pszSubnetMask = pProperties->pszSubnetMask;
    NewProperties.pszParameters = pszNewParameters;

    SetInterfaceProperties(&InterfaceGUID, &NewProperties);

done:
    if (pszNewParameters)
        HeapFree(GetProcessHeap(), 0, pszNewParameters);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    DPRINT("IpDeleteDns() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpSetAddress(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"source", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE},
                          {L"mask", NS_REQ_ZERO, FALSE},
                          {L"gateway", NS_REQ_ZERO, FALSE},
                          {L"gwmetric", NS_REQ_ZERO, FALSE}};
    TOKEN_VALUE ptvSource[] = {{L"static", SOURCE_STATIC},
                               {L"dhcp", SOURCE_DHCP}};
    TOKEN_VALUE ptvGateway[] = {{L"none", GATEWAY_NONE}};
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i, dwSource = SOURCE_UNCHANGED, dwGateway = 0;
    BOOL bHaveName = FALSE, bHaveSource = FALSE, bHaveAddress = FALSE,
         bHaveMask = FALSE, bHaveGateway = FALSE, bHaveMetric = FALSE, bGatewayNone = FALSE;
    IN_ADDR Address, Mask, Gateway;
    PWSTR pszName = NULL, pszAddress = NULL, pszMask = NULL, pszGateway = NULL, pszGwMetric = NULL;
    PWSTR pszParameterBuffer = NULL, pszOldGateway;
    DWORD dwMetric;
    PCWSTR Term;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("IpSetAddress()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    /* Only the tagged, lower case form removes the gateways; look for it before the tag names are cut off */
    for (i = dwCurrentIndex; i < dwArgCount; i++)
    {
        if (wcscmp(argv[i], L"gateway=none") == 0)
            bGatewayNone = TRUE;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* source */
                DPRINT("Tag: source (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvSource),
                                       ptvSource,
                                       &dwSource);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("MatchEnumTag() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("Source: %lu\n", dwSource);
                bHaveSource = TRUE;
                break;

            case 2: /* addr */
                DPRINT("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Address);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("IP Address: %u.%u.%u.%u\n",
                       Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                pszAddress = argv[i + dwCurrentIndex];
                DPRINT("IP Address: %S\n", pszAddress);
                bHaveAddress = TRUE;
                break;

            case 3: /* mask */
                DPRINT("Tag: mask (%S)\n", argv[i + dwCurrentIndex]);
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Mask);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("Subnet Mask: %u.%u.%u.%u\n",
                       Mask.S_un.S_un_b.s_b1, Mask.S_un.S_un_b.s_b2, Mask.S_un.S_un_b.s_b3, Mask.S_un.S_un_b.s_b4);
                pszMask = argv[i + dwCurrentIndex];
                DPRINT("Subnat Mask: %S\n", pszMask);
                bHaveMask = TRUE;
                break;

            case 4: /* gateway */
                DPRINT("Tag: gateway (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvGateway),
                                       ptvGateway,
                                       &dwGateway);
                if (dwError == ERROR_SUCCESS)
                {
                    pszGateway = NULL;
                    pszGwMetric = NULL;
                }
                else
                {
                    dwError = ERROR_SUCCESS;
                    Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                    TRUE,
                                                    &Term,
                                                    &Gateway);
                    if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                    {
                        DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                        PrintMessageFromModule(hDllInstance,
                                            IDS_ERROR_BAD_VALUE,
                                            argv[i + dwCurrentIndex],
                                            pttTags[pdwTagType[i]].pwszTag);
                        dwError = ERROR_SUPPRESS_OUTPUT;
                        break;
                    }
                    pszGateway = argv[i + dwCurrentIndex];
                    DPRINT("Gateway: %u.%u.%u.%u\n",
                        Gateway.S_un.S_un_b.s_b1, Gateway.S_un.S_un_b.s_b2, Gateway.S_un.S_un_b.s_b3, Gateway.S_un.S_un_b.s_b4);
                }
                bHaveGateway = TRUE;
                break;

            case 5: /* gwmetric */
                DPRINT("Tag: gwmetric (%S)\n", argv[i + dwCurrentIndex]);
                dwMetric = wcstoul(argv[i + dwCurrentIndex],
                                   (wchar_t**)&Term,
                                   10);
                if (dwMetric > 9999 || HasOtherText(Term))
                {
                    dwError = ERROR_INVALID_PARAMETER;
                    break;
                }
                pszGwMetric = argv[i + dwCurrentIndex];
                DPRINT("Metric: %lu\n", dwMetric);
                bHaveMetric = TRUE;
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The interface name is mandatory */
    if (bHaveName == FALSE)
        return ERROR_INVALID_SYNTAX;

    /* We need address and mask, or none of them */
    if ((bHaveAddress && !bHaveMask) ||
        (!bHaveAddress && bHaveMask))
        return ERROR_INVALID_SYNTAX;

    /* The source is mandatory: it says what to do with the other values */
    if (!bHaveSource)
        return ERROR_INVALID_SYNTAX;

    /* A metric needs a gateway; the gateway metric is optional (0 = automatic) */
    if (bHaveMetric && !bHaveGateway)
        return ERROR_INVALID_SYNTAX;

    if (bHaveGateway && !bHaveMetric)
        pszGwMetric = L"0";

    /* If we have a static source, we need an address or a gateway */
    if ((dwSource == SOURCE_STATIC) && !bHaveAddress && !bHaveGateway)
        return ERROR_INVALID_SYNTAX;

    /* A fixed configuration does not read the properties: with the lock held it goes on, to a set that fails */
    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr) && !(hr == NETCFG_E_NO_WRITE_LOCK && dwSource == SOURCE_STATIC))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    pszParameterBuffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUFFER_SIZE * sizeof(WCHAR));
    if (pszParameterBuffer == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    if (dwSource == SOURCE_STATIC)
    {
        /* STATIC */
        NewProperties.dwDhcp = 0;
        NewProperties.pszIpAddress = pszAddress;
        NewProperties.pszSubnetMask = pszMask;
        NewProperties.pszParameters = pszParameterBuffer;

        /* On a fixed configuration with a gateway, a new address with gateway=none takes the gateway away */
        /* There are no properties when another process holds the configuration lock */
        if (bGatewayNone && bHaveAddress && !bHaveMetric && pszGateway == NULL &&
            pProperties != NULL && !pProperties->dwDhcp)
        {
            pszOldGateway = ExtractParameterValue(pProperties->pszParameters, L"DefGw");
            if (pszOldGateway != NULL)
            {
                pszGateway = L"none";
                HeapFree(GetProcessHeap(), 0, pszOldGateway);
            }
        }

        if (bHaveGateway)
        {
            StringCchPrintfW(pszParameterBuffer, BUFFER_SIZE,
                             L"DefGw=%s;GwMetric=%s;",
                             pszGateway, pszGwMetric);
        }
        else
        {
            StringCchPrintfW(pszParameterBuffer, BUFFER_SIZE,
                             L"DefGw=%s;GwMetric=%s;",
                             L"0.0.0.0", L"0");
        }
    }
    else if (dwSource == SOURCE_DHCP)
    {
        /* DHCP */
        if (pProperties->dwDhcp)
        {
            PrintMessageFromModule(hDllInstance,
                                   IDS_ERROR_ALREADY_DHCP);
            dwError = ERROR_SUPPRESS_OUTPUT;
            goto done;
        }

        NewProperties.dwDhcp = 1;
        NewProperties.pszIpAddress = NULL;
        NewProperties.pszSubnetMask = NULL;
        NewProperties.pszParameters = pszParameterBuffer;

        StringCchPrintfW(pszParameterBuffer, BUFFER_SIZE,
                         L"DefGw=%s;GwMetric=%s;",
                         L"", L"");
    }

    SetInterfaceProperties(&InterfaceGUID, &NewProperties);

done:
    if (pszParameterBuffer)
        HeapFree(GetProcessHeap(), 0, pszParameterBuffer);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    DPRINT("IpSetAddress() done (Error %lu)\n", dwError);
    return dwError;
}


static
DWORD
WINAPI
IpSetDns(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    TAG_TYPE pttTags[] = {{L"name", NS_REQ_ZERO, FALSE},
                          {L"source", NS_REQ_ZERO, FALSE},
                          {L"addr", NS_REQ_ZERO, FALSE},
                          {L"register", NS_REQ_ZERO, FALSE},
                          {L"validate", NS_REQ_ZERO, FALSE}};
    TOKEN_VALUE ptvSource[] = {{L"static", SOURCE_STATIC},
                               {L"dhcp", SOURCE_DHCP}};
    TOKEN_VALUE ptvRegister[] = {{L"none", REGISTER_NONE},
                                 {L"primary", REGISTER_PRIMARY},
                                 {L"both", REGISTER_BOTH}};
    TOKEN_VALUE ptvValidate[] = {{L"no", 0},
                                 {L"yes", 1}};
    DWORD dwValidate;
    GUID InterfaceGUID;
    PDWORD pdwTagType = NULL;
    DWORD i, dwSource = SOURCE_UNCHANGED;
    BOOL bHaveName = FALSE, bHaveSource = FALSE, bHaveAddress = FALSE /*,
         bHaveRegister = FALSE */;
    IN_ADDR Address;
    PWSTR pszName = NULL, pszAddress = NULL;
    PWSTR pszParameterBuffer = NULL;
    PCWSTR Term;
    DWORD dwRegister = REGISTER_NONE;
    PTCPIP_PROPERTIES pProperties = NULL;
    TCPIP_PROPERTIES NewProperties;
    HRESULT hr;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    DPRINT("IpSetDns()\n");

    pdwTagType = HeapAlloc(GetProcessHeap(),
                           0,
                           (dwArgCount - dwCurrentIndex) * sizeof(DWORD));
    if (pdwTagType == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    dwError = MatchTagsInCmdLine(hDllInstance,
                                 argv,
                                 dwCurrentIndex,
                                 dwArgCount,
                                 pttTags,
                                 ARRAYSIZE(pttTags),
                                 pdwTagType);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("MatchTagsInCmdLine() failed (Error %lu)\n", dwError);
        HeapFree(GetProcessHeap(), 0, pdwTagType);
        return dwError;
    }

    for (i = 0; i < (dwArgCount - dwCurrentIndex); i++)
    {
        DPRINT("Tag %lu: %lu\n", i, pdwTagType[i]);

        switch (pdwTagType[i])
        {
            case 0: /* name */
                DPRINT("Tag: name (%S)\n", argv[i + dwCurrentIndex]);
                dwError = NhGetGuidFromInterfaceName(argv[i + dwCurrentIndex],
                                                     &InterfaceGUID,
                                                     0, 0);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("NhGetGuidFromInterfaceName() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_INVALID_INTERFACE,
                                           argv[i + dwCurrentIndex]);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                pszName = argv[i + dwCurrentIndex];
                DPRINT("Interface: {%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                       InterfaceGUID.Data1, InterfaceGUID.Data2, InterfaceGUID.Data3, InterfaceGUID.Data4[0], InterfaceGUID.Data4[1],
                       InterfaceGUID.Data4[2], InterfaceGUID.Data4[3], InterfaceGUID.Data4[4], InterfaceGUID.Data4[5], InterfaceGUID.Data4[6], InterfaceGUID.Data4[7]);
                bHaveName = TRUE;
                break;

            case 1: /* source */
                DPRINT("Tag: source (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvSource),
                                       ptvSource,
                                       &dwSource);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("MatchEnumTag() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("Source: %lu\n", dwSource);
                bHaveSource = TRUE;
                break;

            case 2: /* addr */
                DPRINT("Tag: addr (%S)\n", argv[i + dwCurrentIndex]);
                if (_wcsicmp(argv[i + dwCurrentIndex], L"none") == 0)
                {
                    /* "none" removes the static servers */
                    pszAddress = NULL;
                    bHaveAddress = TRUE;
                    break;
                }
                Status = RtlIpv4StringToAddressW(argv[i + dwCurrentIndex],
                                                 TRUE,
                                                 &Term,
                                                 &Address);
                if (Status != 0 /*STATUS_SUCCESS*/ || HasOtherText(Term))
                {
                    DPRINT("RtlIpv4StringToAddressW() failed (Status 0x%08lx)\n", Status);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("IP Address: %u.%u.%u.%u\n",
                       Address.S_un.S_un_b.s_b1, Address.S_un.S_un_b.s_b2, Address.S_un.S_un_b.s_b3, Address.S_un.S_un_b.s_b4);
                pszAddress = argv[i + dwCurrentIndex];
                DPRINT("IP Address: %S\n", pszAddress);
                bHaveAddress = TRUE;
                break;

            case 3: /* register */
                DPRINT("Tag: register (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvRegister),
                                       ptvRegister,
                                       &dwRegister);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("MatchEnumTag() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                DPRINT("Register: %lu\n", dwRegister);
//                bHaveRegister = TRUE;
                break;

            case 4: /* validate */
                DPRINT("Tag: validate (%S)\n", argv[i + dwCurrentIndex]);
                dwError = MatchEnumTag(hDllInstance,
                                       argv[i + dwCurrentIndex],
                                       ARRAYSIZE(ptvValidate),
                                       ptvValidate,
                                       &dwValidate);
                if (dwError != ERROR_SUCCESS)
                {
                    DPRINT("MatchEnumTag() failed (Error %lu)\n", dwError);
                    PrintMessageFromModule(hDllInstance,
                                           IDS_ERROR_BAD_VALUE,
                                           argv[i + dwCurrentIndex],
                                           pttTags[pdwTagType[i]].pwszTag);
                    dwError = ERROR_SUPPRESS_OUTPUT;
                    break;
                }
                break;

            default:
                DPRINT1("Unknown tag type %lu\n", pdwTagType[i]);
                break;
        }
    }

    if (pdwTagType)
        HeapFree(GetProcessHeap(), 0, pdwTagType);

    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Check parameters */

    /* The name and source arguments are mandatory */
    if (!bHaveName || !bHaveSource)
        return ERROR_INVALID_SYNTAX;

    /* If we have a static source, we need to have an address */
    if ((dwSource == SOURCE_STATIC) && (!bHaveAddress))
        return ERROR_INVALID_SYNTAX;

    /* If we have a dhcp source, we must not have an address */
    if ((dwSource == SOURCE_DHCP) && (bHaveAddress))
        return ERROR_INVALID_SYNTAX;

    hr = GetInterfaceProperties(&InterfaceGUID, &pProperties);
    if (FAILED(hr))
    {
        PrintMessageFromModule(hDllInstance,
                               IDS_ERROR_GET_PROPERTIES,
                               pszName);
        return ERROR_SUPPRESS_OUTPUT;
    }

    pszParameterBuffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUFFER_SIZE * sizeof(WCHAR));
    if (pszParameterBuffer == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    StringCchPrintfW(pszParameterBuffer, BUFFER_SIZE,
                     L"DNS=%s;DynamicUpdate=%s;NameRegistration=%s;",
                     (pszAddress) ? pszAddress : L"",
                     ((dwRegister == REGISTER_BOTH) || (dwRegister == REGISTER_PRIMARY)) ? L"1" : L"0",
                     (dwRegister == REGISTER_BOTH) ? L"1" : L"0");

    NewProperties.dwDhcp = pProperties->dwDhcp;
    NewProperties.pszIpAddress = pProperties->pszIpAddress;
    NewProperties.pszSubnetMask = pProperties->pszSubnetMask;
    NewProperties.pszParameters = pszParameterBuffer;

    SetInterfaceProperties(&InterfaceGUID, &NewProperties);

done:
    if (pszParameterBuffer)
        HeapFree(GetProcessHeap(), 0, pszParameterBuffer);

    CoTaskMemFree(pProperties);
    pProperties = NULL;

    return dwError;
}


static
PIP_ADAPTER_INFO
GetAdapterInfoList(VOID)
{
    PIP_ADAPTER_INFO pList = NULL;
    ULONG ulSize = 0;
    DWORD dwError;
    INT i;

    /* An adapter can appear between the calls: retry a few times */
    for (i = 0; i < 3; i++)
    {
        dwError = GetAdaptersInfo(pList, &ulSize);
        if (dwError != ERROR_BUFFER_OVERFLOW)
            break;

        if (pList)
            HeapFree(GetProcessHeap(), 0, pList);
        pList = HeapAlloc(GetProcessHeap(), 0, ulSize);
        if (pList == NULL)
            return NULL;
    }

    if (dwError != ERROR_SUCCESS)
    {
        if (pList)
            HeapFree(GetProcessHeap(), 0, pList);
        return NULL;
    }

    return pList;
}


static
PIP_ADAPTER_INFO
FindAdapterInfo(
    _In_opt_ PIP_ADAPTER_INFO pList,
    _In_ DWORD dwIndex)
{
    for (; pList != NULL; pList = pList->Next)
    {
        if (pList->Index == dwIndex)
            return pList;
    }

    return NULL;
}


static
BOOL
IsUsableAddress(
    _In_ PCSTR pszAddress)
{
    return (pszAddress[0] != ANSI_NULL) && (strcmp(pszAddress, "0.0.0.0") != 0);
}


/* "Subnet Prefix: 10.0.2.0/24 (mask 255.255.255.0)", as Windows shows an address and its mask */
static
VOID
PrintSubnetPrefix(
    _In_ PCWSTR pszAddress,
    _In_ PCWSTR pszMask)
{
    IN_ADDR Address, Mask, Network;
    PCWSTR pszEnd;
    WCHAR szNetwork[16], szPrefix[32];
    ULONG ulMask, ulBits = 0;

    if (RtlIpv4StringToAddressW(pszAddress, TRUE, &pszEnd, &Address) != 0 ||
        RtlIpv4StringToAddressW(pszMask, TRUE, &pszEnd, &Mask) != 0)
    {
        PrintMessageFromModule(hDllInstance, IDS_SUBNETMASK, pszMask);
        return;
    }

    ulMask = ((ULONG)Mask.S_un.S_un_b.s_b1 << 24) | ((ULONG)Mask.S_un.S_un_b.s_b2 << 16) |
             ((ULONG)Mask.S_un.S_un_b.s_b3 << 8) | (ULONG)Mask.S_un.S_un_b.s_b4;
    for (; ulMask & 0x80000000; ulMask <<= 1)
        ulBits++;

    Network.S_un.S_addr = Address.S_un.S_addr & Mask.S_un.S_addr;
    RtlIpv4AddressToStringW(&Network, szNetwork);
    StringCchPrintfW(szPrefix, _countof(szPrefix), L"%s/%lu", szNetwork, ulBits);
    PrintMessageFromModule(hDllInstance, IDS_SUBNETPREFIX, szPrefix, pszMask);
}

static
VOID
PrintAnsiAddressAndMask(
    _In_ PCSTR pszAddress,
    _In_ PCSTR pszMask)
{
    WCHAR szAddress[16], szMask[16];

    MultiByteToWideChar(CP_ACP, 0, pszAddress, -1, szAddress, _countof(szAddress));
    szAddress[_countof(szAddress) - 1] = UNICODE_NULL;
    MultiByteToWideChar(CP_ACP, 0, pszMask, -1, szMask, _countof(szMask));
    szMask[_countof(szMask) - 1] = UNICODE_NULL;
    PrintMessageFromModule(hDllInstance, IDS_IPADDRESS, szAddress);
    PrintSubnetPrefix(szAddress, szMask);
}


static
VOID
PrintAnsiMessage(
    _In_ DWORD dwMessageId,
    _In_ PCSTR pszAddress)
{
    WCHAR szAddress[16];

    MultiByteToWideChar(CP_ACP, 0, pszAddress, -1, szAddress, _countof(szAddress));
    szAddress[_countof(szAddress) - 1] = UNICODE_NULL;
    PrintMessageFromModule(hDllInstance, dwMessageId, szAddress);
}


/* A DHCP adapter has no stored address: show the lease */
static
VOID
PrintDhcpAddresses(
    _In_opt_ PIP_ADAPTER_INFO pAdapter,
    _In_ PTCPIP_PROPERTIES pProperties)
{
    PIP_ADDR_STRING pAddress;
    BOOL bAddress = FALSE, bGateway = FALSE;
    PWSTR pBuffer;

    if (pAdapter != NULL)
    {
        for (pAddress = &pAdapter->IpAddressList; pAddress != NULL; pAddress = pAddress->Next)
        {
            if (!IsUsableAddress(pAddress->IpAddress.String))
                continue;

            PrintAnsiAddressAndMask(pAddress->IpAddress.String, pAddress->IpMask.String);
            bAddress = TRUE;
        }
    }

    if (!bAddress)
    {
        PrintMessageFromModule(hDllInstance, IDS_NOIPADDRESS);
        PrintMessageFromModule(hDllInstance, IDS_NOSUBNETMASK);
        return;
    }

    for (pAddress = &pAdapter->GatewayList; pAddress != NULL; pAddress = pAddress->Next)
    {
        if (!IsUsableAddress(pAddress->IpAddress.String))
            continue;

        PrintAnsiMessage(IDS_DEFAULTGATEWAY, pAddress->IpAddress.String);
        bGateway = TRUE;
    }

    if (bGateway)
    {
        /* Without a stored metric the gateway metric is automatic, shown as 0 */
        pBuffer = ExtractParameterValue(pProperties->pszParameters, L"GwMetric");
        PrintMessageFromModule(hDllInstance, IDS_GATEWAYMETRIC, (pBuffer) ? pBuffer : L"0");
        if (pBuffer)
            HeapFree(GetProcessHeap(), 0, pBuffer);
    }
}


/* Print a comma-separated server list, one server per line */
static
VOID
PrintStaticNameServers(
    _In_ PWSTR pszServers)
{
    PWSTR pStart, pEnd;
    DWORD dwMessageId = IDS_STATICNAMESERVER;

    for (pStart = pszServers; pStart != NULL; pStart = pEnd)
    {
        pEnd = wcschr(pStart, L',');
        if (pEnd != NULL)
            *pEnd++ = UNICODE_NULL;

        if (*pStart == UNICODE_NULL)
            continue;

        PrintMessageFromModule(hDllInstance, dwMessageId, pStart);
        dwMessageId = IDS_EMPTYLINE;
    }

    if (dwMessageId == IDS_STATICNAMESERVER)
        PrintMessageFromModule(hDllInstance, IDS_NOSTATICNAMESERVER);
}


static
VOID
PrintDhcpNameServers(
    _In_ DWORD dwIndex)
{
    PIP_PER_ADAPTER_INFO pInfo = NULL;
    PIP_ADDR_STRING pAddress;
    ULONG ulSize = 0;
    DWORD dwMessageId = IDS_DHCPNAMESERVER;
    DWORD dwError;
    INT i;

    /* The server list can grow between the calls: retry once */
    dwError = GetPerAdapterInfo(dwIndex, NULL, &ulSize);
    for (i = 0; i < 2 && dwError == ERROR_BUFFER_OVERFLOW; i++)
    {
        if (pInfo)
            HeapFree(GetProcessHeap(), 0, pInfo);
        pInfo = HeapAlloc(GetProcessHeap(), 0, ulSize);
        if (pInfo == NULL)
            break;
        dwError = GetPerAdapterInfo(dwIndex, pInfo, &ulSize);
    }

    if (pInfo != NULL && dwError != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, pInfo);
        pInfo = NULL;
    }

    if (pInfo != NULL)
    {
        for (pAddress = &pInfo->DnsServerList; pAddress != NULL; pAddress = pAddress->Next)
        {
            if (!IsUsableAddress(pAddress->IpAddress.String))
                continue;

            PrintAnsiMessage(dwMessageId, pAddress->IpAddress.String);
            dwMessageId = IDS_EMPTYLINE;
        }

        HeapFree(GetProcessHeap(), 0, pInfo);
    }

    if (dwMessageId == IDS_DHCPNAMESERVER)
        PrintMessageFromModule(hDllInstance, IDS_NODHCPNAMESERVER);
}


static
DWORD
IpShowAdapters(
    _In_ DWORD DisplayFlags,
    _In_ PWSTR InterfaceName)
{
    IP_INTERFACE_NAME_INFO *pTable = NULL;
    DWORD dwCount = 0, i;
    DWORD dwError;
    WCHAR szFriendlyName[80];
    DWORD dwFriendlyNameSize;
    PTCPIP_PROPERTIES pProperties = NULL;
    PIP_ADAPTER_INFO pAdapterList = NULL;
    PWSTR pBuffer;

    dwError = NhpAllocateAndGetInterfaceInfoFromStack(&pTable,
                                                      &dwCount,
                                                      FALSE,
                                                      GetProcessHeap(),
                                                      0);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("NhpAllocateAndGetInterfaceInfoFromStack() failed (Error %lu)\n", dwError);
        return dwError;
    }

    DPRINT("\nEntries: %lu\n", dwCount);

    pAdapterList = GetAdapterInfoList();

    for (i = 0; i < dwCount; i++)
    {
        DPRINT("\nEntry %lu\n", i);
        DPRINT("Index: %lu\n", pTable[i].Index);
        DPRINT("MediaType: %lu\n", pTable[i].MediaType);
        DPRINT("ConnectionType: %u\n", pTable[i].ConnectionType);
        DPRINT("AccessType: %u\n", pTable[i].AccessType);
        DPRINT("DeviceGuid: %08lx\n", pTable[i].DeviceGuid.Data1);
        DPRINT("InterfaceGuid: %08lx\n", pTable[i].InterfaceGuid.Data1);

        dwFriendlyNameSize = sizeof(szFriendlyName);
        NhGetInterfaceNameFromGuid(&pTable[i].DeviceGuid,
                                   szFriendlyName,
                                   &dwFriendlyNameSize,
                                   0,
                                   0);

        if ((InterfaceName == NULL) || MatchToken(InterfaceName, szFriendlyName))
        {
            PrintMessageFromModule(hDllInstance, IDS_IP_HEADER, szFriendlyName);

            GetInterfaceProperties(&pTable[i].DeviceGuid, &pProperties);

            if (pProperties)
            {
                DPRINT("Dhcp %lu\n", pProperties->dwDhcp);
                DPRINT("IpAddress %S\n", pProperties->pszIpAddress);
                DPRINT("SubnetMask %S\n", pProperties->pszSubnetMask);
                DPRINT("Parameters %S\n", pProperties->pszParameters);

                if (DisplayFlags & DISPLAY_ADRESSES)
                {
                    PrintMessageFromModule(hDllInstance, (pProperties->dwDhcp) ? IDS_DHCP_ON : IDS_DHCP_OFF);

                    if (pProperties->dwDhcp == 0)
                    {
                        if (*pProperties->pszIpAddress == UNICODE_NULL)
                        {
                            PrintMessageFromModule(hDllInstance, IDS_NOIPADDRESS);
                        }
                        else
                        {
                            PrintMessageFromModule(hDllInstance, IDS_IPADDRESS, pProperties->pszIpAddress);
                        }

                        if (*pProperties->pszSubnetMask == UNICODE_NULL)
                        {
                            PrintMessageFromModule(hDllInstance, IDS_NOSUBNETMASK);
                        }
                        else
                        {
                            PrintSubnetPrefix(pProperties->pszIpAddress, pProperties->pszSubnetMask);
                        }

                        pBuffer = ExtractParameterValue(pProperties->pszParameters, L"DefGw");
                        if (pBuffer)
                        {
                            PrintMessageFromModule(hDllInstance, IDS_DEFAULTGATEWAY, pBuffer);
                            HeapFree(GetProcessHeap(), 0, pBuffer);
                        }

                        pBuffer = ExtractParameterValue(pProperties->pszParameters, L"GwMetric");
                        if (pBuffer)
                        {
                            PrintMessageFromModule(hDllInstance, IDS_GATEWAYMETRIC, pBuffer);
                            HeapFree(GetProcessHeap(), 0, pBuffer);
                        }
                    }
                    else
                    {
                        PrintDhcpAddresses(FindAdapterInfo(pAdapterList, pTable[i].Index), pProperties);
                    }

                    pBuffer = ExtractParameterValue(pProperties->pszParameters, L"IfMetric");
                    if (pBuffer)
                    {
                        PrintMessageFromModule(hDllInstance, IDS_INTERFACEMETRIC, pBuffer);
                        HeapFree(GetProcessHeap(), 0, pBuffer);
                    }
                }

                if (DisplayFlags & DISPLAY_DNS)
                {
                    pBuffer = ExtractParameterValue(pProperties->pszParameters, L"DNS");
                    if (pBuffer)
                    {
                        PrintStaticNameServers(pBuffer);
                        HeapFree(GetProcessHeap(), 0, pBuffer);
                    }
                    else if (pProperties->dwDhcp)
                    {
                        PrintDhcpNameServers(pTable[i].Index);
                    }
                    else
                    {
                        PrintMessageFromModule(hDllInstance, IDS_NOSTATICNAMESERVER);
                    }
                }

                CoTaskMemFree(pProperties);
                pProperties = NULL;
            }
        }
    }

    if (pAdapterList)
        HeapFree(GetProcessHeap(), 0, pAdapterList);

    if (pTable)
        HeapFree(GetProcessHeap(), 0, pTable);

    return ERROR_SUCCESS;
}


static
DWORD
WINAPI
IpShowAddresses(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    PWSTR pszInterfaceName = NULL;

    if (dwArgCount - dwCurrentIndex > 1)
        return ERROR_INVALID_PARAMETER;

    if (dwArgCount - dwCurrentIndex == 1)
        pszInterfaceName = argv[dwCurrentIndex];

    return IpShowAdapters(DISPLAY_ADRESSES, pszInterfaceName);
}


static
DWORD
WINAPI
IpShowConfig(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    PWSTR pszInterfaceName = NULL;

    if (dwArgCount - dwCurrentIndex > 1)
        return ERROR_INVALID_PARAMETER;

    if (dwArgCount - dwCurrentIndex == 1)
        pszInterfaceName = argv[dwCurrentIndex];

    return IpShowAdapters(DISPLAY_ADRESSES | DISPLAY_DNS, pszInterfaceName);
}


static
DWORD
WINAPI
IpShowDns(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    PWSTR pszInterfaceName = NULL;

    if (dwArgCount - dwCurrentIndex > 1)
        return ERROR_INVALID_PARAMETER;

    if (dwArgCount - dwCurrentIndex == 1)
        pszInterfaceName = argv[dwCurrentIndex];

    return IpShowAdapters(DISPLAY_DNS, pszInterfaceName);
}


static
DWORD
WINAPI
IpReset(
    LPCWSTR pwszMachine,
    LPWSTR *argv,
    DWORD dwCurrentIndex,
    DWORD dwArgCount,
    DWORD dwFlags,
    LPCVOID pvData,
    BOOL *pbDone)
{
    DPRINT1("IpReset()\n");
    return ERROR_SUCCESS;
}


static
DWORD
WINAPI
IpDumpFn(
    _In_ LPCWSTR pwszRouter,
    _In_ LPWSTR *ppwcArguments,
    _In_ DWORD dwArgCount,
    _In_ LPCVOID pvData)
{
    IP_INTERFACE_NAME_INFO *pTable = NULL;
    DWORD dwCount = 0, i;
    DWORD dwError;
    WCHAR szFriendlyName[80];
    DWORD dwFriendlyNameSize;
    PTCPIP_PROPERTIES pProperties = NULL;
    PWSTR pBuffer;

    DPRINT("IpDumpFn(%S %p %lu %p)\n", pwszRouter, ppwcArguments, dwArgCount, pvData);

    dwError = NhpAllocateAndGetInterfaceInfoFromStack(&pTable,
                                                      &dwCount,
                                                      FALSE,
                                                      GetProcessHeap(),
                                                      0);
    if (dwError != ERROR_SUCCESS)
    {
        DPRINT1("NhpAllocateAndGetInterfaceInfoFromStack() failed (Error %lu)\n", dwError);
        return dwError;
    }

    PrintMessageFromModule(hDllInstance, IDS_DUMP_HEADERLINE);
    PrintMessageFromModule(hDllInstance, IDS_DUMP_IP_HEADER);
    PrintMessageFromModule(hDllInstance, IDS_DUMP_HEADERLINE);
    PrintMessage(L"pushd interface ip\n");
    PrintMessageFromModule(hDllInstance, IDS_DUMP_NEWLINE);

    DPRINT("\nEntries: %lu\n", dwCount);

    for (i = 0; i < dwCount; i++)
    {
        DPRINT("\nEntry %lu\n", i);
        DPRINT("Index: %lu\n", pTable[i].Index);
        DPRINT("MediaType: %lu\n", pTable[i].MediaType);
        DPRINT("ConnectionType: %u\n", pTable[i].ConnectionType);
        DPRINT("AccessType: %u\n", pTable[i].AccessType);
        DPRINT("DeviceGuid: %08lx\n", pTable[i].DeviceGuid.Data1);
        DPRINT("InterfaceGuid: %08lx\n", pTable[i].InterfaceGuid.Data1);

        dwFriendlyNameSize = sizeof(szFriendlyName);
        NhGetInterfaceNameFromGuid(&pTable[i].DeviceGuid,
                                   szFriendlyName,
                                   &dwFriendlyNameSize,
                                   0,
                                   0);

        PrintMessageFromModule(hDllInstance, IDS_DUMP_NEWLINE);
        PrintMessageFromModule(hDllInstance, IDS_DUMP_IP_INTERFACE, szFriendlyName);
        PrintMessageFromModule(hDllInstance, IDS_DUMP_NEWLINE);

        GetInterfaceProperties(&pTable[i].DeviceGuid, &pProperties);

        if (pProperties)
        {
            DPRINT("Dhcp %lu\n", pProperties->dwDhcp);
            DPRINT("IpAddress %S\n", pProperties->pszIpAddress);
            DPRINT("SubnetMask %S\n", pProperties->pszSubnetMask);
            DPRINT("Parameters %S\n", pProperties->pszParameters);

            if (pProperties->dwDhcp)
            {
                PrintMessage(L"set address name=\"%s\" source=dhcp\n",
                             szFriendlyName);
            }
            else
            {
                PrintMessage(L"set address name=\"%s\" source=static addr=%s mask=%s\n",
                             szFriendlyName, pProperties->pszIpAddress, pProperties->pszSubnetMask);
            }

            if (pProperties->dwDhcp)
            {
                PrintMessage(L"set dns name=\"%s\" source=dhcp\n",
                             szFriendlyName);
            }
            else
            {
                pBuffer = ExtractParameterValue(pProperties->pszParameters, L"DNS");
                if (pBuffer)
                {
                    PrintMessage(L"set dns name=\"%s\" source=static addr=%s\n",
                                 szFriendlyName, pBuffer);
                    HeapFree(GetProcessHeap(), 0, pBuffer);
                }
            }

            CoTaskMemFree(pProperties);
            pProperties = NULL;
        }
    }

    PrintMessageFromModule(hDllInstance, IDS_DUMP_NEWLINE);
    PrintMessage(L"popd\n");
    PrintMessageFromModule(hDllInstance, IDS_DUMP_IP_FOOTER);
    PrintMessageFromModule(hDllInstance, IDS_DUMP_NEWLINE);

    if (pTable)
        HeapFree(GetProcessHeap(), 0, pTable);


    return ERROR_SUCCESS;
}


static
DWORD
IpRegisterContext(
    _In_ LPWSTR pwszContext,
    _In_ const GUID *pguidHelper)
{
    NS_CONTEXT_ATTRIBUTES ContextAttributes;

    ZeroMemory(&ContextAttributes, sizeof(ContextAttributes));
    ContextAttributes.dwVersion = 1;
    ContextAttributes.pwszContext = pwszContext;
    ContextAttributes.guidHelper = *pguidHelper;

    ContextAttributes.ulNumTopCmds = sizeof(IpTopCommands) / sizeof(CMD_ENTRY);
    ContextAttributes.pTopCmds = IpTopCommands;

    ContextAttributes.ulNumGroups = sizeof(IpGroups) / sizeof(CMD_GROUP_ENTRY);
    ContextAttributes.pCmdGroups = IpGroups;

    ContextAttributes.pfnDumpFn = IpDumpFn;

    RegisterContext(&ContextAttributes);

    return ERROR_SUCCESS;
}


static
DWORD
WINAPI
IpStart(
    _In_ const GUID *pguidParent,
    _In_ DWORD dwVersion)
{
    DPRINT1("IpStart()\n");

    return IpRegisterContext(L"ip", &GUID_IFMON_IP);
}


/* "interface ipv4" is the same context as "interface ip" (Windows 10 answers both) */
static
DWORD
WINAPI
Ipv4Start(
    _In_ const GUID *pguidParent,
    _In_ DWORD dwVersion)
{
    return IpRegisterContext(L"ipv4", &GUID_IFMON_IPV4);
}


DWORD
WINAPI
RegisterIpv4Helper(VOID)
{
    NS_HELPER_ATTRIBUTES HelperAttributes;
    GUID guidParent = GUID_IFMON_INTERFACE;

    ZeroMemory(&HelperAttributes, sizeof(HelperAttributes));
    HelperAttributes.dwVersion  = 1;
    HelperAttributes.guidHelper = GUID_IFMON_IPV4;
    HelperAttributes.pfnStart = Ipv4Start;
    HelperAttributes.pfnStop = NULL;
    RegisterHelper(&guidParent, &HelperAttributes);

    return ERROR_SUCCESS;
}


DWORD
WINAPI
RegisterIpHelper(VOID)
{
    NS_HELPER_ATTRIBUTES HelperAttributes;
    GUID guidParent = GUID_IFMON_INTERFACE;

    DPRINT1("RegisterIpHelper()\n");

    ZeroMemory(&HelperAttributes, sizeof(HelperAttributes));
    HelperAttributes.dwVersion  = 1;
    HelperAttributes.guidHelper = GUID_IFMON_IP;
    HelperAttributes.pfnStart = IpStart;
    HelperAttributes.pfnStop = NULL;
    RegisterHelper(&guidParent, &HelperAttributes);

    return ERROR_SUCCESS;
}
