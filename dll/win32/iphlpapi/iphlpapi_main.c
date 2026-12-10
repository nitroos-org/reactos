/*
 * iphlpapi dll implementation
 *
 * Copyright (C) 2003 Juan Lang
 *               2018 Pierre Schweitzer
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#define DEBUG

#include <config.h>
#include "iphlpapi_private.h"
#include "ipv6net.h"
#include <strsafe.h>
#include <psapi.h>

WINE_DEFAULT_DEBUG_CHANNEL(iphlpapi);

typedef struct _NAME_SERVER_LIST_CONTEXT {
    ULONG uSizeAvailable;
    ULONG uSizeRequired;
    PIP_PER_ADAPTER_INFO pData;
    UINT NumServers;
    IP_ADDR_STRING *pLastAddr;
} NAME_SERVER_LIST_CONTEXT, *PNAME_SERVER_LIST_CONTEXT;

/* Pending NotifyAddrChange requests: the OVERLAPPED the caller passed and the
 * file handle that carries the request. Closing the handle cancels the request. */
typedef struct _ADDR_NOTIFY {
    struct _ADDR_NOTIFY *Next;
    LPOVERLAPPED Overlapped;
    HANDLE File;
} ADDR_NOTIFY;

static ADDR_NOTIFY *NotifyList;
static CRITICAL_SECTION NotifyLock;
void NotifyRegistrationInit(void);
void NotifyRegistrationFree(void);

BOOL WINAPI DllMain (HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
  switch (fdwReason) {
    case DLL_PROCESS_ATTACH:
      DisableThreadLibraryCalls( hinstDLL );
      InitializeCriticalSection(&NotifyLock);
      NotifyRegistrationInit();
      interfaceMapInit();
      break;

    case DLL_PROCESS_DETACH:
      interfaceMapFree();
      NotifyRegistrationFree();
      DeleteCriticalSection(&NotifyLock);
      break;
  }
  return TRUE;
}

/******************************************************************
 *    AddIPAddress (IPHLPAPI.@)
 *
 * PARAMS
 *  Address [In]
 *  IpMask [In]
 *  IfIndex [In]
 *  NTEContext [In/Out]
 *  NTEInstance [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AddIPAddress(IPAddr Address, IPMask Netmask, DWORD IfIndex, PULONG NteContext, PULONG NteInstance)
{
    return RtlNtStatusToDosError(addIPAddress(Address, Netmask, IfIndex, NteContext, NteInstance));
}

DWORD getInterfaceGatewayByIndex(DWORD index)
{
    DWORD ndx, retVal = 0;
    RouteTable *table = getRouteTable();
    if (!table) return 0;

    for (ndx = 0; ndx < table->numRoutes; ndx++)
    {
        if ((table->routes[ndx].ifIndex == (index)) && (table->routes[ndx].dest == 0))
            retVal = table->routes[ndx].gateway;
    }
    HeapFree(GetProcessHeap(), 0, table);
    return retVal;
}

/******************************************************************
 *    AllocateAndGetIfTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppIfTable [Out] -- pointer into which the MIB_IFTABLE is
 *   allocated and returned.
 *  bOrder [In] -- passed to GetIfTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS -- ERROR_INVALID_PARAMETER if ppIfTable is NULL, whatever
 *  GetIfTable returns otherwise
 */
DWORD WINAPI AllocateAndGetIfTableFromStack(PMIB_IFTABLE *ppIfTable,
 BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppIfTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n", ppIfTable,
   (DWORD)bOrder, heap, flags);
  if (!ppIfTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppIfTable = NULL;
    ret = GetIfTable(*ppIfTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppIfTable = (PMIB_IFTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetIfTable(*ppIfTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppIfTable);
        *ppIfTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetIpAddrTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppIpAddrTable [Out]
 *  bOrder [In] -- passed to GetIpAddrTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetIpAddrTableFromStack(PMIB_IPADDRTABLE *ppIpAddrTable,
 BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppIpAddrTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n",
   ppIpAddrTable, (DWORD)bOrder, heap, flags);
  if (!ppIpAddrTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppIpAddrTable = NULL;
    ret = GetIpAddrTable(*ppIpAddrTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppIpAddrTable = (PMIB_IPADDRTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetIpAddrTable(*ppIpAddrTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppIpAddrTable);
        *ppIpAddrTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetIpForwardTableFromStack (IPHLPAPI.@)
 *
 *  ppIpForwardTable [Out] -- pointer into which the MIB_IPFORWARDTABLE is
 *   allocated and returned.
 *  bOrder [In] -- passed to GetIfTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS -- ERROR_INVALID_PARAMETER if ppIfTable is NULL, whatever
 *  GetIpForwardTable returns otherwise
 */
DWORD WINAPI AllocateAndGetIpForwardTableFromStack(PMIB_IPFORWARDTABLE *
 ppIpForwardTable, BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppIpForwardTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n",
   ppIpForwardTable, (DWORD)bOrder, heap, flags);
  if (!ppIpForwardTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppIpForwardTable = NULL;
    ret = GetIpForwardTable(*ppIpForwardTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppIpForwardTable = (PMIB_IPFORWARDTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetIpForwardTable(*ppIpForwardTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppIpForwardTable);
        *ppIpForwardTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetIpNetTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppIpNetTable [Out]
 *  bOrder [In] -- passed to GetIpNetTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetIpNetTableFromStack(PMIB_IPNETTABLE *ppIpNetTable,
 BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppIpNetTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n",
   ppIpNetTable, (DWORD)bOrder, heap, flags);
  if (!ppIpNetTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppIpNetTable = NULL;
    ret = GetIpNetTable(*ppIpNetTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppIpNetTable = (PMIB_IPNETTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetIpNetTable(*ppIpNetTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppIpNetTable);
        *ppIpNetTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetTcpTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppTcpTable [Out]
 *  bOrder [In] -- passed to GetTcpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetTcpTableFromStack(PMIB_TCPTABLE *ppTcpTable,
 BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppTcpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n",
   ppTcpTable, (DWORD)bOrder, heap, flags);
  if (!ppTcpTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppTcpTable = NULL;
    ret = GetTcpTable(*ppTcpTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppTcpTable = (PMIB_TCPTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetTcpTable(*ppTcpTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppTcpTable);
        *ppTcpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetTcpExTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppTcpTable [Out]
 *  bOrder [In] -- passed to GetExtendedTcpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *  family [In] -- passed to GetExtendedTcpTable to select INET family
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetTcpExTableFromStack(PVOID *ppTcpTable,
 BOOL bOrder, HANDLE heap, DWORD flags, DWORD family)
{
  DWORD ret;

  TRACE("ppTcpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx, family 0x%08lx\n",
   ppTcpTable, (DWORD)bOrder, heap, flags, family);
  if (!ppTcpTable)
    ret = ERROR_INVALID_PARAMETER;
  else if (family == AF_INET6)
    /* this function never had an IPv6 table; GetExtendedTcpTable has (Windows Server 2022) */
    ret = ERROR_NOT_SUPPORTED;
  else {
    DWORD dwSize = 0;

    *ppTcpTable = NULL;
    ret = GetExtendedTcpTable(*ppTcpTable, &dwSize, bOrder, family, TCP_TABLE_OWNER_PID_ALL, 0);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppTcpTable = (PMIB_TCPTABLE_OWNER_PID)HeapAlloc(heap, flags, dwSize);
      ret = GetExtendedTcpTable(*ppTcpTable, &dwSize, bOrder, family, TCP_TABLE_OWNER_PID_ALL, 0);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppTcpTable);
        *ppTcpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetTcpExTable2FromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppTcpTable [Out]
 *  bOrder [In] -- passed to GetExtendedTcpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *  family [In] -- passed to GetExtendedTcpTable to select INET family
 *  class [In] -- passed to GetExtendedTcpTable to select information
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetTcpExTable2FromStack(PVOID *ppTcpTable,
 BOOL bOrder, HANDLE heap, DWORD flags, DWORD family, TCP_TABLE_CLASS class)
{
  DWORD ret;

  TRACE("ppTcpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx, family %ld, class %ld\n",
   ppTcpTable, (DWORD)bOrder, heap, flags, family, class);
  if (!ppTcpTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppTcpTable = NULL;
    ret = GetExtendedTcpTable(*ppTcpTable, &dwSize, bOrder, family, class, 0);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppTcpTable = HeapAlloc(heap, flags, dwSize);
      ret = GetExtendedTcpTable(*ppTcpTable, &dwSize, bOrder, family, class, 0);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppTcpTable);
        *ppTcpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetUdpTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppUdpTable [Out]
 *  bOrder [In] -- passed to GetUdpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetUdpTableFromStack(PMIB_UDPTABLE *ppUdpTable,
 BOOL bOrder, HANDLE heap, DWORD flags)
{
  DWORD ret;

  TRACE("ppUdpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx\n",
   ppUdpTable, (DWORD)bOrder, heap, flags);
  if (!ppUdpTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppUdpTable = NULL;
    ret = GetUdpTable(*ppUdpTable, &dwSize, bOrder);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppUdpTable = (PMIB_UDPTABLE)HeapAlloc(heap, flags, dwSize);
      ret = GetUdpTable(*ppUdpTable, &dwSize, bOrder);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppUdpTable);
        *ppUdpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetUdpExTableFromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppUdpTable [Out]
 *  bOrder [In] -- passed to GetExtendedUdpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *  family [In] -- passed to GetExtendedUdpTable to select INET family
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetUdpExTableFromStack(PVOID *ppUdpTable,
 BOOL bOrder, HANDLE heap, DWORD flags, DWORD family)
{
  DWORD ret;

  TRACE("ppUdpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx, family 0x%08lx\n",
   ppUdpTable, (DWORD)bOrder, heap, flags, family);
  if (!ppUdpTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppUdpTable = NULL;
    ret = GetExtendedUdpTable(*ppUdpTable, &dwSize, bOrder, family, UDP_TABLE_OWNER_PID, 0);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppUdpTable = (PMIB_UDPTABLE_OWNER_PID)HeapAlloc(heap, flags, dwSize);
      ret = GetExtendedUdpTable(*ppUdpTable, &dwSize, bOrder, family, UDP_TABLE_OWNER_PID, 0);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppUdpTable);
        *ppUdpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    AllocateAndGetUdpExTable2FromStack (IPHLPAPI.@)
 *
 * PARAMS
 *  ppUdpTable [Out]
 *  bOrder [In] -- passed to GetExtendedUdpTable to order the table
 *  heap [In] -- heap from which the table is allocated
 *  flags [In] -- flags to HeapAlloc
 *  family [In] -- passed to GetExtendedUdpTable to select INET family
 *  class [In] -- passed to GetExtendedUdpTable to select information
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI AllocateAndGetUdpExTable2FromStack(PVOID *ppUdpTable,
 BOOL bOrder, HANDLE heap, DWORD flags, DWORD family, UDP_TABLE_CLASS class)
{
  DWORD ret;

  TRACE("ppUdpTable %p, bOrder %ld, heap 0x%p, flags 0x%08lx, family %ld, class %ld\n",
   ppUdpTable, (DWORD)bOrder, heap, flags, family, class);
  if (!ppUdpTable)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD dwSize = 0;

    *ppUdpTable = NULL;
    ret = GetExtendedUdpTable(*ppUdpTable, &dwSize, bOrder, family, class, 0);
    if (ret == ERROR_INSUFFICIENT_BUFFER) {
      *ppUdpTable = HeapAlloc(heap, flags, dwSize);
      ret = GetExtendedUdpTable(*ppUdpTable, &dwSize, bOrder, family, class, 0);
      if (ret != NO_ERROR) {
        HeapFree(heap, flags, *ppUdpTable);
        *ppUdpTable = NULL;
      }
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    CreateIpForwardEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  pRoute [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI CreateIpForwardEntry(PMIB_IPFORWARDROW pRoute)
{
    return createIpForwardEntry( pRoute );
}


/******************************************************************
 *    CreateIpNetEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  pArpEntry [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI CreateIpNetEntry(PMIB_IPNETROW pArpEntry)
{
  TRACE("pArpEntry %p\n", pArpEntry);
  /* could use SIOCSARP on systems that support it, not sure I want to */
  FIXME(":stub\n");
  return (DWORD) 0;
}


/******************************************************************
 *    CreateProxyArpEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  dwAddress [In]
 *  dwMask [In]
 *  dwIfIndex [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI CreateProxyArpEntry(DWORD dwAddress, DWORD dwMask, DWORD dwIfIndex)
{
  TRACE("dwAddress 0x%08lx, dwMask 0x%08lx, dwIfIndex 0x%08lx\n", dwAddress,
   dwMask, dwIfIndex);
  FIXME(":stub\n");
  /* marking Win2K+ functions not supported */
  return ERROR_NOT_SUPPORTED;
}


/******************************************************************
 *    DeleteIPAddress (IPHLPAPI.@)
 *
 * PARAMS
 *  NTEContext [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI DeleteIPAddress(ULONG NTEContext)
{
  TRACE("NTEContext %ld\n", NTEContext);
  return RtlNtStatusToDosError(deleteIpAddress(NTEContext));
}


/******************************************************************
 *    DeleteIpForwardEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  pRoute [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI DeleteIpForwardEntry(PMIB_IPFORWARDROW pRoute)
{
    return deleteIpForwardEntry( pRoute );
}


/******************************************************************
 *    DeleteIpNetEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  pArpEntry [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI DeleteIpNetEntry(PMIB_IPNETROW pArpEntry)
{
  TRACE("pArpEntry %p\n", pArpEntry);
  /* could use SIOCDARP on systems that support it, not sure I want to */
  FIXME(":stub\n");
  return (DWORD) 0;
}


/******************************************************************
 *    DeleteProxyArpEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  dwAddress [In]
 *  dwMask [In]
 *  dwIfIndex [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI DeleteProxyArpEntry(DWORD dwAddress, DWORD dwMask, DWORD dwIfIndex)
{
  TRACE("dwAddress 0x%08lx, dwMask 0x%08lx, dwIfIndex 0x%08lx\n", dwAddress,
   dwMask, dwIfIndex);
  FIXME(":stub\n");
  /* marking Win2K+ functions not supported */
  return ERROR_NOT_SUPPORTED;
}

/******************************************************************
 *    EnableRouter (IPHLPAPI.@)
 *
 * PARAMS
 *  pHandle [In/Out]
 *  pOverlapped [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI EnableRouter(HANDLE * pHandle, OVERLAPPED * pOverlapped)
{
  TRACE("pHandle %p, pOverlapped %p\n", pHandle, pOverlapped);
  FIXME(":stub\n");
  /* could echo "1" > /proc/net/sys/net/ipv4/ip_forward, not sure I want to
     could map EACCESS to ERROR_ACCESS_DENIED, I suppose
     marking Win2K+ functions not supported */
  return ERROR_NOT_SUPPORTED;
}


/******************************************************************
 *    FlushIpNetTable (IPHLPAPI.@)
 *
 * PARAMS
 *  dwIfIndex [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI FlushIpNetTable(DWORD dwIfIndex)
{
  TRACE("dwIfIndex 0x%08lx\n", dwIfIndex);
  FIXME(":stub\n");
  /* this flushes the arp cache of the given index
     marking Win2K+ functions not supported */
  return ERROR_NOT_SUPPORTED;
}


/* GetAdapterIndex (IPHLPAPI.@) is in netio.c, which knows the interface guids */


/******************************************************************
 *    GetAdaptersInfo (IPHLPAPI.@)
 *
 * PARAMS
 *  pAdapterInfo [In/Out]
 *  pOutBufLen [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetAdaptersInfo(PIP_ADAPTER_INFO pAdapterInfo, PULONG pOutBufLen)
{
  DWORD ret;

  TRACE("pAdapterInfo %p, pOutBufLen %p\n", pAdapterInfo, pOutBufLen);
  if (!pOutBufLen)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD numNonLoopbackInterfaces = getNumNonLoopbackInterfaces();

    if (numNonLoopbackInterfaces > 0) {
      /* this calculation assumes only one address in the IP_ADDR_STRING lists of the gateway, DHCP and WINS servers
         (they can have max one entry per list). The address list of an adapter has the additional addresses
         (AddIPAddress beside its first one) after the adapters, as IP_ADDR_STRING entries */
      InterfaceIndexTable *table = getNonLoopbackInterfaceIndexTable();
      IPAddrEntry **extra = NULL;
      DWORD *extraCount = NULL, totalExtra = 0, extraNdx;
      ULONG size = sizeof(IP_ADAPTER_INFO) * numNonLoopbackInterfaces;

      if (table) {
        extra = calloc(table->numIndexes ? table->numIndexes : 1, sizeof(*extra));
        extraCount = calloc(table->numIndexes ? table->numIndexes : 1, sizeof(*extraCount));
        if (extra && extraCount) {
          for (extraNdx = 0; extraNdx < table->numIndexes; extraNdx++) {
            getInterfaceAdditionalAddresses(table->indexes[extraNdx], &extra[extraNdx], &extraCount[extraNdx]);
            totalExtra += extraCount[extraNdx];
          }
        }
        size = sizeof(IP_ADAPTER_INFO) * table->numIndexes + sizeof(IP_ADDR_STRING) * totalExtra;
      }

      if (!pAdapterInfo || *pOutBufLen < size) {
        *pOutBufLen = size;
        ret = ERROR_BUFFER_OVERFLOW;
        if (table) {
          if (extra) {
            for (extraNdx = 0; extraNdx < table->numIndexes; extraNdx++)
              HeapFree(GetProcessHeap(), 0, extra[extraNdx]);
          }
          free(extra);
          free(extraCount);
          free(table);
        }
      }
      else {
        if (table) {
          if (!extra || !extraCount) {
            ret = ERROR_OUTOFMEMORY;
            free(extra);
            free(extraCount);
            free(table);
          }
          else {
            DWORD ndx;
            PIP_ADDR_STRING extraStrings = (PIP_ADDR_STRING)(pAdapterInfo + table->numIndexes);
            HKEY hKey;
            BOOL winsEnabled = FALSE;
            IP_ADDRESS_STRING primaryWINS, secondaryWINS;

            memset(pAdapterInfo, 0, size);
            /* @@ Wine registry key: HKCU\Software\Wine\Network */
            if (RegOpenKeyA(HKEY_CURRENT_USER, "Software\\Wine\\Network", &hKey) == ERROR_SUCCESS) {
              DWORD size = sizeof(primaryWINS.String);
              unsigned long addr;

              RegQueryValueExA(hKey, "WinsServer", NULL, NULL,
               (PBYTE)primaryWINS.String, &size);
              addr = inet_addr(primaryWINS.String);
              if (addr != INADDR_NONE && addr != INADDR_ANY)
                winsEnabled = TRUE;
              size = sizeof(secondaryWINS.String);
              RegQueryValueExA(hKey, "BackupWinsServer", NULL, NULL,
               (PBYTE)secondaryWINS.String, &size);
              addr = inet_addr(secondaryWINS.String);
              if (addr != INADDR_NONE && addr != INADDR_ANY)
                winsEnabled = TRUE;
              RegCloseKey(hKey);
            }
            TRACE("num of index is %lu\n", table->numIndexes);
            for (ndx = 0; ndx < table->numIndexes; ndx++) {
              PIP_ADAPTER_INFO ptr = &pAdapterInfo[ndx];
              DWORD addrLen = sizeof(ptr->Address), type;
              const char *ifname =
                  getInterfaceNameByIndex(table->indexes[ndx]);
              if (!ifname) {
                  ret = ERROR_OUTOFMEMORY;
                  break;
              }

              /* on Win98 this is left empty, but whatever */
              strncpy(ptr->AdapterName,ifname,sizeof(ptr->AdapterName));
              consumeInterfaceName(ifname);
              ptr->AdapterName[MAX_ADAPTER_NAME_LENGTH] = '\0';
              {
                /* the guid is in upper case; the description is the one of the row of the interface table */
                char *c;
                MIB_IFROW descrRow;

                for (c = ptr->AdapterName; *c; c++)
                  if (*c >= 'a' && *c <= 'f')
                    *c = *c - 'a' + 'A';
                memset(&descrRow, 0, sizeof(descrRow));
                descrRow.dwIndex = table->indexes[ndx];
                if (GetIfEntry(&descrRow) == NO_ERROR) {
                  DWORD n = min(descrRow.dwDescrLen, (DWORD)MAX_ADAPTER_DESCRIPTION_LENGTH);

                  memcpy(ptr->Description, descrRow.bDescr, n);
                  ptr->Description[n] = '\0';
                }
              }
              getInterfacePhysicalByIndex(table->indexes[ndx], &addrLen,
               ptr->Address, &type);
              /* MS defines address length and type as UINT in some places and
                 DWORD in others, **sigh**.  Don't want to assume that PUINT and
                 PDWORD are equiv (64-bit?) */
              ptr->AddressLength = addrLen;
              ptr->Type = type;
              ptr->Index = table->indexes[ndx];
              toIPAddressString(getInterfaceIPAddrByIndex(table->indexes[ndx]),
               ptr->IpAddressList.IpAddress.String);
              toIPAddressString(getInterfaceMaskByIndex(table->indexes[ndx]),
               ptr->IpAddressList.IpMask.String);
              ptr->IpAddressList.Context = ptr->Index;
              if (extraCount[ndx]) {
                PIP_ADDR_STRING prev = &ptr->IpAddressList;
                DWORD k;

                for (k = 0; k < extraCount[ndx]; k++) {
                  PIP_ADDR_STRING cur = extraStrings++;

                  toIPAddressString(extra[ndx][k].iae_addr, cur->IpAddress.String);
                  toIPAddressString(extra[ndx][k].iae_mask, cur->IpMask.String);
                  cur->Context = extra[ndx][k].iae_context;
                  cur->Next = NULL;
                  prev->Next = cur;
                  prev = cur;
                }
              }
              {
                unsigned int gateway = getInterfaceGatewayByIndex(table->indexes[ndx]);

                toIPAddressString(gateway, ptr->GatewayList.IpAddress.String);
                /* the gateway is a host route: its mask is all ones */
                if (gateway)
                  strcpy(ptr->GatewayList.IpMask.String, "255.255.255.255");
              }
              getDhcpInfoForAdapter(table->indexes[ndx], ptr);
              if (winsEnabled) {
                ptr->HaveWins = TRUE;
                memcpy(ptr->PrimaryWinsServer.IpAddress.String,
                 primaryWINS.String, sizeof(primaryWINS.String));
                memcpy(ptr->SecondaryWinsServer.IpAddress.String,
                 secondaryWINS.String, sizeof(secondaryWINS.String));
              }
              if (ndx < table->numIndexes - 1)
                ptr->Next = &pAdapterInfo[ndx + 1];
              else
                ptr->Next = NULL;
            }
            ret = NO_ERROR;
            for (ndx = 0; ndx < table->numIndexes; ndx++)
              HeapFree(GetProcessHeap(), 0, extra[ndx]);
            free(extra);
            free(extraCount);
            free(table);
          }
        }
        else
          ret = ERROR_OUTOFMEMORY;
      }
    }
    else
      ret = ERROR_NO_DATA;
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    GetBestInterface (IPHLPAPI.@)
 *
 * PARAMS
 *  dwDestAddr [In]
 *  pdwBestIfIndex [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetBestInterface(IPAddr dwDestAddr, PDWORD pdwBestIfIndex)
{
  DWORD ret;

  TRACE("dwDestAddr 0x%08lx, pdwBestIfIndex %p\n", dwDestAddr, pdwBestIfIndex);
  if (!pdwBestIfIndex)
    ret = ERROR_INVALID_PARAMETER;
  else {
    MIB_IPFORWARDROW ipRow;

    ret = GetBestRoute(dwDestAddr, 0, &ipRow);
    if (ret == ERROR_SUCCESS)
      *pdwBestIfIndex = ipRow.dwForwardIfIndex;
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    GetBestRoute (IPHLPAPI.@)
 *
 * PARAMS
 *  dwDestAddr [In]
 *  dwSourceAddr [In]
 *  OUT [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetBestRoute(DWORD dwDestAddr, DWORD dwSourceAddr, PMIB_IPFORWARDROW pBestRoute)
{
  PMIB_IPFORWARDTABLE table;
  DWORD ret;

  TRACE("dwDestAddr 0x%08lx, dwSourceAddr 0x%08lx, pBestRoute %p\n", dwDestAddr,
   dwSourceAddr, pBestRoute);
  if (!pBestRoute)
    return ERROR_INVALID_PARAMETER;

  AllocateAndGetIpForwardTableFromStack(&table, FALSE, GetProcessHeap(), 0);
  if (table) {
    DWORD ndx, minMaskSize, matchedNdx = 0;

    for (ndx = 0, minMaskSize = 255; ndx < table->dwNumEntries; ndx++) {
      if ((dwDestAddr & table->table[ndx].dwForwardMask) ==
       (table->table[ndx].dwForwardDest & table->table[ndx].dwForwardMask)) {
        DWORD hostMaskSize;

        if (!_BitScanForward(&hostMaskSize, ntohl(table->table[ndx].dwForwardMask)))
        {
            hostMaskSize = 32;
        }
        if (hostMaskSize < minMaskSize) {
          minMaskSize = hostMaskSize;
          matchedNdx = ndx;
        }
      }
    }
    memcpy(pBestRoute, &table->table[matchedNdx], sizeof(MIB_IPFORWARDROW));
    HeapFree(GetProcessHeap(), 0, table);
    ret = ERROR_SUCCESS;
  }
  else
    ret = ERROR_OUTOFMEMORY;
  TRACE("returning %ld\n", ret);
  return ret;
}

static int TcpTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b) {
    PMIB_TCPROW rowA = (PMIB_TCPROW)a, rowB = (PMIB_TCPROW)b;

    ret = rowA->dwLocalAddr - rowB->dwLocalAddr;
    if (ret == 0) {
      ret = rowA->dwLocalPort - rowB->dwLocalPort;
      if (ret == 0) {
        ret = rowA->dwRemoteAddr - rowB->dwRemoteAddr;
        if (ret == 0)
          ret = rowA->dwRemotePort - rowB->dwRemotePort;
      }
    }
  }
  else
    ret = 0;
  return ret;
}

/* The order of the IPv6 TCP tables: local address, scope, port, remote address, scope, port. The DWORDs are compared
 * as unsigned values (a difference of two of them is not an int); the three row layouts only differ in where the
 * key is */
static int Tcp6CompareDword(DWORD A, DWORD B)
{
    return (A > B) - (A < B);
}

static int Tcp6CompareKeys(const void *LocalA, DWORD LocalScopeA, DWORD LocalPortA,
                           const void *RemoteA, DWORD RemoteScopeA, DWORD RemotePortA,
                           const void *LocalB, DWORD LocalScopeB, DWORD LocalPortB,
                           const void *RemoteB, DWORD RemoteScopeB, DWORD RemotePortB)
{
    int ret = memcmp(LocalA, LocalB, 16);

    if (ret == 0)
        ret = Tcp6CompareDword(LocalScopeA, LocalScopeB);
    if (ret == 0)
        ret = Tcp6CompareDword(LocalPortA, LocalPortB);
    if (ret == 0)
        ret = memcmp(RemoteA, RemoteB, 16);
    if (ret == 0)
        ret = Tcp6CompareDword(RemoteScopeA, RemoteScopeB);
    if (ret == 0)
        ret = Tcp6CompareDword(RemotePortA, RemotePortB);
    return ret;
}

static int __cdecl Tcp6TableSorter(const void *a, const void *b)
{
    const MIB_TCP6ROW_OWNER_PID *A = a, *B = b;

    return Tcp6CompareKeys(A->ucLocalAddr, A->dwLocalScopeId, A->dwLocalPort,
                           A->ucRemoteAddr, A->dwRemoteScopeId, A->dwRemotePort,
                           B->ucLocalAddr, B->dwLocalScopeId, B->dwLocalPort,
                           B->ucRemoteAddr, B->dwRemoteScopeId, B->dwRemotePort);
}

static int __cdecl Tcp6Table2Sorter(const void *a, const void *b)
{
    const MIB_TCP6ROW2 *A = a, *B = b;

    return Tcp6CompareKeys(&A->LocalAddr, A->dwLocalScopeId, A->dwLocalPort,
                           &A->RemoteAddr, A->dwRemoteScopeId, A->dwRemotePort,
                           &B->LocalAddr, B->dwLocalScopeId, B->dwLocalPort,
                           &B->RemoteAddr, B->dwRemoteScopeId, B->dwRemotePort);
}

static int __cdecl Tcp6TableSorter2(const void *a, const void *b)
{
    const MIB_TCP6ROW *A = a, *B = b;

    return Tcp6CompareKeys(&A->LocalAddr, A->dwLocalScopeId, A->dwLocalPort,
                           &A->RemoteAddr, A->dwRemoteScopeId, A->dwRemotePort,
                           &B->LocalAddr, B->dwLocalScopeId, B->dwLocalPort,
                           &B->RemoteAddr, B->dwRemoteScopeId, B->dwRemotePort);
}

/* The IPv6 TCP table (AF_INET6): the owner-pid classes, while the stack has IPv6 on. With IPv6 off it is not
 * there, as before (ERROR_INVALID_PARAMETER); the other classes are not implemented for IPv6 */
static DWORD GetExtendedTcp6Table(PVOID pTcpTable, PDWORD pdwSize, BOOL bOrder, TCP_TABLE_CLASS TableClass)
{
    PMIB_TCP6TABLE_OWNER_PID Ours, Theirs = pTcpTable;
    IPV6_STATE State;
    DWORD i, Count, Size;

    if (!Ipv6GetState(&State))
    {
        UNIMPLEMENTED;
        return ERROR_INVALID_PARAMETER;
    }
    Ipv6FreeState(&State);

    if (TableClass != TCP_TABLE_OWNER_PID_ALL && TableClass != TCP_TABLE_OWNER_PID_LISTENER &&
        TableClass != TCP_TABLE_OWNER_PID_CONNECTIONS)
    {
        UNIMPLEMENTED;
        return ERROR_INVALID_PARAMETER;
    }

    Ours = getTcp6Table();
    if (!Ours)
        return ERROR_NOT_ENOUGH_MEMORY;

    /* Keep the rows of the class, in place */
    for (i = 0, Count = 0; i < Ours->dwNumEntries; i++)
    {
        BOOL Listener = (Ours->table[i].dwState == MIB_TCP_STATE_LISTEN);

        if (TableClass == TCP_TABLE_OWNER_PID_ALL ||
            (TableClass == TCP_TABLE_OWNER_PID_LISTENER && Listener) ||
            (TableClass == TCP_TABLE_OWNER_PID_CONNECTIONS && !Listener))
        {
            Ours->table[Count++] = Ours->table[i];
        }
    }
    Ours->dwNumEntries = Count;

    Size = FIELD_OFFSET(MIB_TCP6TABLE_OWNER_PID, table) + Count * sizeof(MIB_TCP6ROW_OWNER_PID);
    if (Size > *pdwSize || !Theirs)
    {
        *pdwSize = Size;
        HeapFree(GetProcessHeap(), 0, Ours);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    memcpy(Theirs, Ours, Size);
    if (bOrder)
        qsort(Theirs->table, Theirs->dwNumEntries, sizeof(MIB_TCP6ROW_OWNER_PID), Tcp6TableSorter);
    HeapFree(GetProcessHeap(), 0, Ours);
    return NO_ERROR;
}

/******************************************************************
 *    GetExtendedTcpTable (IPHLPAPI.@)
 *
 * Get the table of TCP endpoints available to the application.
 *
 * PARAMS
 *  pTcpTable [Out]    table struct with the filtered TCP endpoints available to application
 *  pdwSize   [In/Out] estimated size of the structure returned in pTcpTable, in bytes
 *  bOrder    [In]     whether to order the table
 *  ulAf	[in]	version of IP used by the TCP endpoints
 *  TableClass [in]	type of the TCP table structure from TCP_TABLE_CLASS
 *  Reserved [in]	reserved - this value must be zero
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: either ERROR_INSUFFICIENT_BUFFER or ERROR_INVALID_PARAMETER
 */
DWORD WINAPI GetExtendedTcpTable(PVOID pTcpTable, PDWORD pdwSize, BOOL bOrder, ULONG ulAf, TCP_TABLE_CLASS TableClass, ULONG Reserved)
{
    DWORD i, count, size;
	DWORD ret = NO_ERROR;

    if (!pdwSize)
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (ulAf == AF_INET6)
        return GetExtendedTcp6Table(pTcpTable, pdwSize, bOrder, TableClass);

    if (ulAf != AF_INET)
    {
        UNIMPLEMENTED;
        return ERROR_INVALID_PARAMETER;
    }

    switch (TableClass)
    {
        case TCP_TABLE_BASIC_ALL:
        {
            PMIB_TCPTABLE pOurTcpTable = getTcpTable(ClassBasic);
            PMIB_TCPTABLE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                size = FIELD_OFFSET(MIB_TCPTABLE, table) + pOurTcpTable->dwNumEntries * sizeof(MIB_TCPROW);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirTcpTable, pOurTcpTable, size);

                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(),0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_BASIC_CONNECTIONS:
        {
            PMIB_TCPTABLE pOurTcpTable = getTcpTable(ClassBasic);
            PMIB_TCPTABLE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].State != MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE, table) + count * sizeof(MIB_TCPROW);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].State != MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_BASIC_LISTENER:
        {
            PMIB_TCPTABLE pOurTcpTable = getTcpTable(ClassBasic);
            PMIB_TCPTABLE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].State == MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE, table) + count * sizeof(MIB_TCPROW);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].State == MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_PID_ALL:
        {
            PMIB_TCPTABLE_OWNER_PID pOurTcpTable = getTcpTable(ClassModulePid);
            PMIB_TCPTABLE_OWNER_PID pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_PID, table) + pOurTcpTable->dwNumEntries * sizeof(MIB_TCPROW_OWNER_PID);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirTcpTable, pOurTcpTable, size);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_PID), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_PID_CONNECTIONS:
        {
            PMIB_TCPTABLE_OWNER_PID pOurTcpTable = getTcpTable(ClassModulePid);
            PMIB_TCPTABLE_OWNER_PID pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].dwState != MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_PID, table) + count * sizeof(MIB_TCPROW_OWNER_PID);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].dwState != MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW_OWNER_PID));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_PID), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_PID_LISTENER:
        {
            PMIB_TCPTABLE_OWNER_PID pOurTcpTable = getTcpTable(ClassModulePid);
            PMIB_TCPTABLE_OWNER_PID pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].dwState == MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_PID, table) + count * sizeof(MIB_TCPROW_OWNER_PID);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].dwState == MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW_OWNER_PID));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_PID), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_MODULE_ALL:
        {
            PMIB_TCPTABLE_OWNER_MODULE pOurTcpTable = getTcpTable(ClassModule);
            PMIB_TCPTABLE_OWNER_MODULE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_MODULE, table) + pOurTcpTable->dwNumEntries * sizeof(MIB_TCPROW_OWNER_MODULE);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirTcpTable, pOurTcpTable, size);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_MODULE), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_MODULE_CONNECTIONS:
        {
            PMIB_TCPTABLE_OWNER_MODULE pOurTcpTable = getTcpTable(ClassModule);
            PMIB_TCPTABLE_OWNER_MODULE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].dwState != MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_MODULE, table) + count * sizeof(MIB_TCPROW_OWNER_MODULE);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].dwState != MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW_OWNER_MODULE));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_MODULE), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        case TCP_TABLE_OWNER_MODULE_LISTENER:
        {
            PMIB_TCPTABLE_OWNER_MODULE pOurTcpTable = getTcpTable(ClassModule);
            PMIB_TCPTABLE_OWNER_MODULE pTheirTcpTable = pTcpTable;

            if (pOurTcpTable)
            {
                for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                {
                    if (pOurTcpTable->table[i].dwState == MIB_TCP_STATE_LISTEN)
                    {
                        ++count;
                    }
                }

                size = FIELD_OFFSET(MIB_TCPTABLE_OWNER_MODULE, table) + count * sizeof(MIB_TCPROW_OWNER_MODULE);
                if (size > *pdwSize || !pTheirTcpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    pTheirTcpTable->dwNumEntries = count;

                    for (i = 0, count = 0; i < pOurTcpTable->dwNumEntries; ++i)
                    {
                        if (pOurTcpTable->table[i].dwState == MIB_TCP_STATE_LISTEN)
                        {
                            memcpy(&pTheirTcpTable->table[count], &pOurTcpTable->table[i], sizeof(MIB_TCPROW_OWNER_MODULE));
                            ++count;
                        }
                    }
                    ASSERT(count == pTheirTcpTable->dwNumEntries);

                    /* Don't sort on PID, so use basic helper */
                    if (bOrder)
                        qsort(pTheirTcpTable->table, pTheirTcpTable->dwNumEntries,
                              sizeof(MIB_TCPROW_OWNER_MODULE), TcpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurTcpTable);
            }
        }
        break;

        default:
            ret = ERROR_INVALID_PARAMETER;
            break;
    }

    return ret;
}

static int UdpTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b) {
    PMIB_UDPROW rowA = (PMIB_UDPROW)a, rowB = (PMIB_UDPROW)b;

    ret = rowA->dwLocalAddr - rowB->dwLocalAddr;
    if (ret == 0)
      ret = rowA->dwLocalPort - rowB->dwLocalPort;
  }
  else
    ret = 0;
  return ret;
}

/* IPv6 rows of every class start with the address (16 bytes), the scope id and the port */
static int Udp6TableSorter(const void *a, const void *b)
{
    const MIB_UDP6ROW_OWNER_PID *rowA = a, *rowB = b;
    int ret = memcmp(rowA->ucLocalAddr, rowB->ucLocalAddr, sizeof(rowA->ucLocalAddr));

    if (ret == 0)
        ret = (int)rowA->dwLocalScopeId - (int)rowB->dwLocalScopeId;
    if (ret == 0)
        ret = (int)ntohs((USHORT)rowA->dwLocalPort) - (int)ntohs((USHORT)rowB->dwLocalPort);
    return ret;
}

/* The IPv6 UDP table (AF_INET6): every class, while the stack has IPv6 on. With IPv6 off it is not there, as
 * before (ERROR_INVALID_PARAMETER) */
static DWORD GetExtendedUdp6Table(PVOID pUdpTable, PDWORD pdwSize, BOOL bOrder, UDP_TABLE_CLASS TableClass)
{
    PMIB_UDP6TABLE_OWNER_PID Ours;
    IPV6_STATE State;
    DWORD i, RowSize, Size;
    PBYTE Out;

    if (!Ipv6GetState(&State))
    {
        UNIMPLEMENTED;
        return ERROR_INVALID_PARAMETER;
    }
    Ipv6FreeState(&State);

    switch (TableClass)
    {
        case UDP_TABLE_BASIC: RowSize = sizeof(MIB_UDP6ROW); break;
        case UDP_TABLE_OWNER_PID: RowSize = sizeof(MIB_UDP6ROW_OWNER_PID); break;
        case UDP_TABLE_OWNER_MODULE: RowSize = sizeof(MIB_UDP6ROW_OWNER_MODULE); break;
        default: return ERROR_INVALID_PARAMETER;
    }
    C_ASSERT(FIELD_OFFSET(MIB_UDP6TABLE, table) == FIELD_OFFSET(MIB_UDP6TABLE_OWNER_PID, table));
    C_ASSERT(FIELD_OFFSET(MIB_UDP6TABLE_OWNER_MODULE, table) == 8);

    Ours = getUdp6Table();
    if (!Ours)
        return ERROR_NOT_ENOUGH_MEMORY;

    /* The module table's rows are 8-byte aligned (its timestamp) */
    Size = ((TableClass == UDP_TABLE_OWNER_MODULE) ? FIELD_OFFSET(MIB_UDP6TABLE_OWNER_MODULE, table) :
                                                      FIELD_OFFSET(MIB_UDP6TABLE_OWNER_PID, table)) +
           Ours->dwNumEntries * RowSize;
    if (Size > *pdwSize || !pUdpTable)
    {
        *pdwSize = Size;
        HeapFree(GetProcessHeap(), 0, Ours);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    if (bOrder)
        qsort(Ours->table, Ours->dwNumEntries, sizeof(MIB_UDP6ROW_OWNER_PID), Udp6TableSorter);

    ZeroMemory(pUdpTable, Size);
    *(PDWORD)pUdpTable = Ours->dwNumEntries;
    Out = (PBYTE)pUdpTable + Size - Ours->dwNumEntries * RowSize;
    for (i = 0; i < Ours->dwNumEntries; i++, Out += RowSize)
    {
        PMIB_UDP6ROW_OWNER_PID Row = &Ours->table[i];

        if (TableClass == UDP_TABLE_BASIC)
        {
            PMIB_UDP6ROW Basic = (PMIB_UDP6ROW)Out;

            memcpy(&Basic->dwLocalAddr, Row->ucLocalAddr, sizeof(Row->ucLocalAddr));
            Basic->dwLocalScopeId = Row->dwLocalScopeId;
            Basic->dwLocalPort = Row->dwLocalPort;
        }
        else if (TableClass == UDP_TABLE_OWNER_PID)
        {
            memcpy(Out, Row, sizeof(*Row));
        }
        else
        {
            PMIB_UDP6ROW_OWNER_MODULE Module = (PMIB_UDP6ROW_OWNER_MODULE)Out;

            memcpy(Module->ucLocalAddr, Row->ucLocalAddr, sizeof(Row->ucLocalAddr));
            Module->dwLocalScopeId = Row->dwLocalScopeId;
            Module->dwLocalPort = Row->dwLocalPort;
            Module->dwOwningPid = Row->dwOwningPid;
        }
    }

    *pdwSize = Size;
    HeapFree(GetProcessHeap(), 0, Ours);
    return NO_ERROR;
}

/******************************************************************
 *    GetExtendedUdpTable (IPHLPAPI.@)
 *
 * Get the table of UDP endpoints available to the application.
 *
 * PARAMS
 *  pUdpTable [Out]    table struct with the filtered UDP endpoints available to application
 *  pdwSize   [In/Out] estimated size of the structure returned in pUdpTable, in bytes
 *  bOrder    [In]     whether to order the table
 *  ulAf	[in]	version of IP used by the UDP endpoints
 *  TableClass [in]	type of the UDP table structure from UDP_TABLE_CLASS
 *  Reserved [in]	reserved - this value must be zero
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: either ERROR_INSUFFICIENT_BUFFER or ERROR_INVALID_PARAMETER
 */
DWORD WINAPI GetExtendedUdpTable(PVOID pUdpTable, PDWORD pdwSize, BOOL bOrder, ULONG ulAf, UDP_TABLE_CLASS TableClass, ULONG Reserved)
{
    DWORD size;
    DWORD ret = NO_ERROR;

    if (!pdwSize)
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (ulAf == AF_INET6)
        return GetExtendedUdp6Table(pUdpTable, pdwSize, bOrder, TableClass);

    if (ulAf != AF_INET)
    {
        UNIMPLEMENTED;
        return ERROR_INVALID_PARAMETER;
    }

    switch (TableClass)
    {
        case UDP_TABLE_BASIC:
        {
            PMIB_UDPTABLE pOurUdpTable = getUdpTable(ClassBasic);
            PMIB_UDPTABLE pTheirUdpTable = pUdpTable;

            if (pOurUdpTable)
            {
                size = FIELD_OFFSET(MIB_UDPTABLE, table) + pOurUdpTable->dwNumEntries * sizeof(MIB_UDPROW);
                if (size > *pdwSize || !pTheirUdpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirUdpTable, pOurUdpTable, size);

                    if (bOrder)
                        qsort(pTheirUdpTable->table, pTheirUdpTable->dwNumEntries,
                              sizeof(MIB_UDPROW), UdpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurUdpTable);
            }
        }
        break;

        case UDP_TABLE_OWNER_PID:
        {
            PMIB_UDPTABLE_OWNER_PID pOurUdpTable = getUdpTable(ClassModulePid);
            PMIB_UDPTABLE_OWNER_PID pTheirUdpTable = pUdpTable;

            if (pOurUdpTable)
            {
                size = FIELD_OFFSET(MIB_UDPTABLE_OWNER_PID, table) + pOurUdpTable->dwNumEntries * sizeof(MIB_UDPROW_OWNER_PID);
                if (size > *pdwSize || !pTheirUdpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirUdpTable, pOurUdpTable, size);

                    if (bOrder)
                        qsort(pTheirUdpTable->table, pTheirUdpTable->dwNumEntries,
                              sizeof(MIB_UDPROW_OWNER_PID), UdpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurUdpTable);
            }
        }
        break;

        case UDP_TABLE_OWNER_MODULE:
        {
            PMIB_UDPTABLE_OWNER_MODULE pOurUdpTable = getUdpTable(ClassModule);
            PMIB_UDPTABLE_OWNER_MODULE pTheirUdpTable = pUdpTable;

            if (pOurUdpTable)
            {
                size = FIELD_OFFSET(MIB_UDPTABLE_OWNER_MODULE, table) + pOurUdpTable->dwNumEntries * sizeof(MIB_UDPROW_OWNER_MODULE);
                if (size > *pdwSize || !pTheirUdpTable)
                {
                    *pdwSize = size;
                    ret = ERROR_INSUFFICIENT_BUFFER;
                }
                else
                {
                    memcpy(pTheirUdpTable, pOurUdpTable, size);

                    if (bOrder)
                        qsort(pTheirUdpTable->table, pTheirUdpTable->dwNumEntries,
                              sizeof(MIB_UDPROW_OWNER_MODULE), UdpTableSorter);
                }

                HeapFree(GetProcessHeap(), 0, pOurUdpTable);
            }
        }
        break;

        default:
            ret = ERROR_INVALID_PARAMETER;
            break;
    }

    return ret;
}


/******************************************************************
 *    GetFriendlyIfIndex (IPHLPAPI.@)
 *
 * PARAMS
 *  IfIndex [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetFriendlyIfIndex(DWORD IfIndex)
{
  /* windows doesn't validate these, either, just makes sure the top byte is
     cleared.  I assume my ifenum module never gives an index with the top
     byte set. */
  TRACE("returning %ld\n", IfIndex);
  return IfIndex;
}


/******************************************************************
 *    GetIcmpStatistics (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIcmpStatistics(PMIB_ICMP pStats)
{
  DWORD ret;

  TRACE("pStats %p\n", pStats);
  ret = getICMPStats(pStats);
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    GetIfEntry (IPHLPAPI.@)
 *
 * PARAMS
 *  pIfRow [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIfEntry(PMIB_IFROW pIfRow)
{
  DWORD ret;
  const char *name;

  TRACE("pIfRow %p\n", pIfRow);
  if (!pIfRow)
    return ERROR_INVALID_PARAMETER;

  name = getInterfaceNameByIndex(pIfRow->dwIndex);
  if (name) {
    ret = getInterfaceEntryByIndex(pIfRow->dwIndex, pIfRow);
    if (ret == NO_ERROR)
      ret = getInterfaceStatsByName(name, pIfRow);
    if (ret == NO_ERROR)
      setLegacyIfRowNames(pIfRow);
    consumeInterfaceName(name);
  }
  else
    ret = ERROR_INVALID_DATA;
  TRACE("returning %ld\n", ret);
  return ret;
}


static int IfTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b)
    ret = ((PMIB_IFROW)a)->dwIndex - ((PMIB_IFROW)b)->dwIndex;
  else
    ret = 0;
  return ret;
}


/******************************************************************
 *    GetIfTable (IPHLPAPI.@)
 *
 * PARAMS
 *  pIfTable [In/Out]
 *  pdwSize [In/Out]
 *  bOrder [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIfTable(PMIB_IFTABLE pIfTable, PULONG pdwSize, BOOL bOrder)
{
  DWORD ret;

  TRACE("pIfTable %p, pdwSize %p, bOrder %ld\n", pdwSize, pdwSize,
   (DWORD)bOrder);
  if (!pdwSize)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD numInterfaces = getNumInterfaces();
    ULONG size;
    TRACE("GetIfTable: numInterfaces = %d\n", (int)numInterfaces);
    size = sizeof(MIB_IFTABLE) + (numInterfaces - 1) * sizeof(MIB_IFROW);

    if (!pIfTable || *pdwSize < size) {
      *pdwSize = size;
      ret = ERROR_INSUFFICIENT_BUFFER;
    }
    else {
      InterfaceIndexTable *table = getInterfaceIndexTable();

      if (table) {
        size = sizeof(MIB_IFTABLE) + (table->numIndexes - 1) *
         sizeof(MIB_IFROW);
        if (*pdwSize < size) {
          *pdwSize = size;
          ret = ERROR_INSUFFICIENT_BUFFER;
        }
        else {
          DWORD ndx;

          pIfTable->dwNumEntries = 0;
          for (ndx = 0; ndx < table->numIndexes; ndx++) {
            pIfTable->table[ndx].dwIndex = table->indexes[ndx];
            GetIfEntry(&pIfTable->table[ndx]);
            pIfTable->dwNumEntries++;
          }
          if (bOrder)
            qsort(pIfTable->table, pIfTable->dwNumEntries, sizeof(MIB_IFROW),
             IfTableSorter);
          ret = NO_ERROR;
        }
        free(table);
      }
      else
        ret = ERROR_OUTOFMEMORY;
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


/******************************************************************
 *    GetInterfaceInfo (IPHLPAPI.@)
 *
 * PARAMS
 *  pIfTable [In/Out]
 *  dwOutBufLen [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetInterfaceInfo(PIP_INTERFACE_INFO pIfTable, PULONG dwOutBufLen)
{
  DWORD ret;

  TRACE("pIfTable %p, dwOutBufLen %p\n", pIfTable, dwOutBufLen);
  if (!dwOutBufLen)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD numNonLoopbackInterfaces = getNumNonLoopbackInterfaces();
    ULONG size;
    TRACE("numNonLoopbackInterfaces == 0x%x\n", numNonLoopbackInterfaces);
    size = sizeof(IP_INTERFACE_INFO) + (numNonLoopbackInterfaces) *
     sizeof(IP_ADAPTER_INDEX_MAP);

    if (!pIfTable || *dwOutBufLen < size) {
      *dwOutBufLen = size;
      ret = ERROR_INSUFFICIENT_BUFFER;
    }
    else {
      InterfaceIndexTable *table = getNonLoopbackInterfaceIndexTable();

      if (table) {
        TRACE("table->numIndexes == 0x%x\n", table->numIndexes);
        size = sizeof(IP_INTERFACE_INFO) + (table->numIndexes) *
         sizeof(IP_ADAPTER_INDEX_MAP);
        if (*dwOutBufLen < size) {
          *dwOutBufLen = size;
          ret = ERROR_INSUFFICIENT_BUFFER;
        }
        else {
          DWORD ndx;

          pIfTable->NumAdapters = 0;
          for (ndx = 0; ndx < table->numIndexes; ndx++) {
            const char *walker, *name;
            WCHAR *assigner;

            pIfTable->Adapter[ndx].Index = table->indexes[ndx];
            name = getInterfaceNameByIndex(table->indexes[ndx]);
            wcscpy(pIfTable->Adapter[ndx].Name, L"\\DEVICE\\TCPIP_");
            for (walker = name, assigner = &pIfTable->Adapter[ndx].Name[14];
             walker && *walker &&
             assigner - pIfTable->Adapter[ndx].Name < MAX_ADAPTER_NAME - 1 - 14;
             walker++, assigner++)
              /* the guid is in upper case, as in the name of the interface table's row */
              *assigner = (*walker >= 'a' && *walker <= 'f') ? *walker - 'a' + 'A' : *walker;
            *assigner = 0;
            consumeInterfaceName(name);
            pIfTable->NumAdapters++;
          }
          ret = NO_ERROR;
        }
        free(table);
      }
      else
        ret = ERROR_OUTOFMEMORY;
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


static int IpAddrTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b)
    ret = ((PMIB_IPADDRROW)a)->dwAddr - ((PMIB_IPADDRROW)b)->dwAddr;
  else
    ret = 0;
  return ret;
}


/******************************************************************
 *    GetIpAddrTable (IPHLPAPI.@)
 *
 * PARAMS
 *  pIpAddrTable [In/Out]
 *  pdwSize [In/Out]
 *  bOrder [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIpAddrTable(PMIB_IPADDRTABLE pIpAddrTable, PULONG pdwSize, BOOL bOrder)
{
  DWORD ret;

  TRACE("pIpAddrTable %p, pdwSize %p, bOrder %ld\n", pIpAddrTable, pdwSize,
   (DWORD)bOrder);
  if (!pdwSize)
    ret = ERROR_INVALID_PARAMETER;
  else {
    InterfaceIndexTable *table = getInterfaceIndexTable();

    if (table) {
      /* The additional addresses of an interface (AddIPAddress beside its first one) are rows of their own */
      IPAddrEntry **extra = calloc(table->numIndexes ? table->numIndexes : 1, sizeof(*extra));
      DWORD *extraCount = calloc(table->numIndexes ? table->numIndexes : 1, sizeof(*extraCount));

      if (extra && extraCount) {
        DWORD ndx, total = table->numIndexes;
        ULONG size;

        for (ndx = 0; ndx < table->numIndexes; ndx++) {
          getInterfaceAdditionalAddresses(table->indexes[ndx], &extra[ndx], &extraCount[ndx]);
          total += extraCount[ndx];
        }
        size = sizeof(MIB_IPADDRTABLE) + ((total ? total : 1) - 1) * sizeof(MIB_IPADDRROW);
        if (!pIpAddrTable || *pdwSize < size) {
          *pdwSize = size;
          ret = ERROR_INSUFFICIENT_BUFFER;
        }
        else {
          DWORD bcast, row = 0, k;

          pIpAddrTable->dwNumEntries = 0;
          for (ndx = 0; ndx < table->numIndexes; ndx++) {
            pIpAddrTable->table[row].dwIndex = table->indexes[ndx];
            pIpAddrTable->table[row].dwAddr =
             getInterfaceIPAddrByIndex(table->indexes[ndx]);
            pIpAddrTable->table[row].dwMask =
             getInterfaceMaskByIndex(table->indexes[ndx]);
            /* the dwBCastAddr member isn't the broadcast address, it indicates
             * whether the interface uses the 1's broadcast address (1) or the
             * 0's broadcast address (0).
             */
            bcast = getInterfaceBCastAddrByIndex(table->indexes[ndx]);
            pIpAddrTable->table[row].dwBCastAddr =
             (bcast & pIpAddrTable->table[row].dwMask) ? 1 : 0;
            /* FIXME: hardcoded reasm size, not sure where to get it */
            pIpAddrTable->table[row].dwReasmSize = 65535;
            pIpAddrTable->table[row].unused1 = 0;
            pIpAddrTable->table[row].wType = MIB_IPADDR_PRIMARY; /* aka unused2 */
            pIpAddrTable->dwNumEntries++;
            row++;
            for (k = 0; k < extraCount[ndx] && row < total; k++) {
              pIpAddrTable->table[row].dwIndex = table->indexes[ndx];
              pIpAddrTable->table[row].dwAddr = extra[ndx][k].iae_addr;
              pIpAddrTable->table[row].dwMask = extra[ndx][k].iae_mask;
              pIpAddrTable->table[row].dwBCastAddr =
               (extra[ndx][k].iae_bcastaddr & extra[ndx][k].iae_mask) ? 1 : 0;
              pIpAddrTable->table[row].dwReasmSize = 65535;
              pIpAddrTable->table[row].unused1 = 0;
              pIpAddrTable->table[row].wType = MIB_IPADDR_PRIMARY;
              pIpAddrTable->dwNumEntries++;
              row++;
            }
          }
          if (bOrder)
            qsort(pIpAddrTable->table, pIpAddrTable->dwNumEntries,
             sizeof(MIB_IPADDRROW), IpAddrTableSorter);
          ret = NO_ERROR;
        }
        for (ndx = 0; ndx < table->numIndexes; ndx++)
          HeapFree(GetProcessHeap(), 0, extra[ndx]);
      }
      else
        ret = ERROR_OUTOFMEMORY;
      free(extra);
      free(extraCount);
      free(table);
    }
    else
      ret = ERROR_OUTOFMEMORY;
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


static int IpForwardTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b) {
    PMIB_IPFORWARDROW rowA = (PMIB_IPFORWARDROW)a, rowB = (PMIB_IPFORWARDROW)b;

    ret = rowA->dwForwardDest - rowB->dwForwardDest;
    if (ret == 0) {
      ret = rowA->dwForwardProto - rowB->dwForwardProto;
      if (ret == 0) {
        ret = rowA->dwForwardPolicy - rowB->dwForwardPolicy;
        if (ret == 0)
          ret = rowA->dwForwardNextHop - rowB->dwForwardNextHop;
      }
    }
  }
  else
    ret = 0;
  return ret;
}


/******************************************************************
 *    GetIpForwardTable (IPHLPAPI.@)
 *
 * PARAMS
 *  pIpForwardTable [In/Out]
 *  pdwSize [In/Out]
 *  bOrder [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIpForwardTable(PMIB_IPFORWARDTABLE pIpForwardTable, PULONG pdwSize, BOOL bOrder)
{
  DWORD ret;

  TRACE("pIpForwardTable %p, pdwSize %p, bOrder %ld\n", pIpForwardTable,
        pdwSize, (DWORD)bOrder);
  if (!pdwSize)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD numRoutes = getNumRoutes();
    ULONG sizeNeeded = sizeof(MIB_IPFORWARDTABLE) + (numRoutes - 1) *
     sizeof(MIB_IPFORWARDROW);

    if (!pIpForwardTable || *pdwSize < sizeNeeded) {
      *pdwSize = sizeNeeded;
      ret = ERROR_INSUFFICIENT_BUFFER;
    }
    else {
      RouteTable *table = getRouteTable();
      if (table) {
        sizeNeeded = sizeof(MIB_IPFORWARDTABLE) + (table->numRoutes - 1) *
         sizeof(MIB_IPFORWARDROW);
        if (*pdwSize < sizeNeeded) {
          *pdwSize = sizeNeeded;
          ret = ERROR_INSUFFICIENT_BUFFER;
        }
        else {
          DWORD ndx;

          pIpForwardTable->dwNumEntries = table->numRoutes;
          for (ndx = 0; ndx < table->numRoutes; ndx++) {
            pIpForwardTable->table[ndx].dwForwardIfIndex =
             table->routes[ndx].ifIndex;
            pIpForwardTable->table[ndx].dwForwardDest =
             table->routes[ndx].dest;
            pIpForwardTable->table[ndx].dwForwardMask =
             table->routes[ndx].mask;
            pIpForwardTable->table[ndx].dwForwardPolicy = 0;
            pIpForwardTable->table[ndx].dwForwardNextHop =
             table->routes[ndx].gateway;
            /* A route through a gateway is indirect; one to a destination on the link (no gateway, or
               the address of the interface itself) is direct, as GetIpForwardTable2 reports it */
            {
              DWORD gateway = table->routes[ndx].gateway;

              pIpForwardTable->table[ndx].dwForwardType =
               (gateway && gateway != getInterfaceIPAddrByIndex(table->routes[ndx].ifIndex)) ?
               MIB_IPROUTE_TYPE_INDIRECT : MIB_IPROUTE_TYPE_DIRECT;
            }
            /* FIXME: other protos might be appropriate, e.g. the default route
               is typically set with MIB_IPPROTO_NETMGMT instead */
            pIpForwardTable->table[ndx].dwForwardProto = MIB_IPPROTO_LOCAL;
            /* punt on age and AS */
            pIpForwardTable->table[ndx].dwForwardAge = 0;
            pIpForwardTable->table[ndx].dwForwardNextHopAS = 0;
            pIpForwardTable->table[ndx].dwForwardMetric1 =
             table->routes[ndx].metric;
            /* rest of the metrics are 0.. */
            pIpForwardTable->table[ndx].dwForwardMetric2 = 0;
            pIpForwardTable->table[ndx].dwForwardMetric3 = 0;
            pIpForwardTable->table[ndx].dwForwardMetric4 = 0;
            pIpForwardTable->table[ndx].dwForwardMetric5 = 0;
          }
          if (bOrder)
            qsort(pIpForwardTable->table, pIpForwardTable->dwNumEntries,
             sizeof(MIB_IPFORWARDROW), IpForwardTableSorter);
          ret = NO_ERROR;
        }
        HeapFree(GetProcessHeap(), 0, table);
      }
      else
        ret = ERROR_OUTOFMEMORY;
    }
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


static int IpNetTableSorter(const void *a, const void *b)
{
  int ret;

  if (a && b) {
    const MIB_IPNETROW *rowA = a, *rowB = b;
    DWORD addrA = ntohl(rowA->dwAddr), addrB = ntohl(rowB->dwAddr);

    /* by interface, then by address (the address in host order, as it reads) */
    if (rowA->dwIndex != rowB->dwIndex)
      ret = rowA->dwIndex < rowB->dwIndex ? -1 : 1;
    else
      ret = addrA < addrB ? -1 : (addrA > addrB ? 1 : 0);
  }
  else
    ret = 0;
  return ret;
}


/******************************************************************
 *    GetIpNetTable (IPHLPAPI.@)
 *
 * PARAMS
 *  pIpNetTable [In/Out]
 *  pdwSize [In/Out]
 *  bOrder [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIpNetTable(PMIB_IPNETTABLE pIpNetTable, PULONG pdwSize, BOOL bOrder)
{
  DWORD ret = NO_ERROR;

  TRACE("pIpNetTable %p, pdwSize %p, bOrder %d\n", pIpNetTable, pdwSize,
   (DWORD)bOrder);
  if (!pdwSize)
    ret = ERROR_INVALID_PARAMETER;
  else {
    DWORD numEntries = getNumArpEntries();
    ULONG size = sizeof(MIB_IPNETTABLE);

    if (numEntries > 1)
      size += (numEntries - 1) * sizeof(MIB_IPNETROW);
    if (numEntries == 0) {
      /* an empty table is ERROR_NO_DATA, not a table with no rows (measured on Windows Server 2022) */
      ret = ERROR_NO_DATA;
    }
    else if (!pIpNetTable || *pdwSize < size) {
      *pdwSize = size;
      ret = ERROR_INSUFFICIENT_BUFFER;
    }
    else {
      PMIB_IPNETTABLE table = getArpTable();
      if (table) {
        size = sizeof(MIB_IPNETTABLE);
        if (table->dwNumEntries > 1)
          size += (table->dwNumEntries - 1) * sizeof(MIB_IPNETROW);
        if (table->dwNumEntries == 0) {
          ret = ERROR_NO_DATA;
        }
        else if (*pdwSize < size) {
          *pdwSize = size;
          ret = ERROR_INSUFFICIENT_BUFFER;
        }
        else {
          *pdwSize = size;
          memcpy(pIpNetTable, table, size);
          if (bOrder)
            qsort(pIpNetTable->table, pIpNetTable->dwNumEntries,
             sizeof(MIB_IPNETROW), IpNetTableSorter);
          ret = NO_ERROR;
        }
        HeapFree(GetProcessHeap(), 0, table);
      }
    }
  }
  TRACE("returning %d\n", ret);
  return ret;
}


/******************************************************************
 *    GetIpStatistics (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIpStatistics(PMIB_IPSTATS pStats)
{
    return GetIpStatisticsEx(pStats, PF_INET);
}

/******************************************************************
 *    GetIpStatisticsEx (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *  dwFamily [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetIpStatisticsEx(PMIB_IPSTATS pStats, DWORD dwFamily)
{
    HANDLE tcpFile;
    DWORD ret;

    if (!pStats)
        return ERROR_INVALID_PARAMETER;

    if (dwFamily != AF_INET && dwFamily != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    /* IPv6 has counters of its own while the stack has IPv6 on; off it is answered as before */
    if (dwFamily == AF_INET6 && Ipv6GetIpStatistics(pStats))
        return NO_ERROR;

    if (!NT_SUCCESS(openTcpFile(&tcpFile, FILE_READ_ATTRIBUTES)))
        return ERROR_NOT_SUPPORTED;

    TRACE("pStats %p\n", pStats);
    ret = getIPStats(tcpFile, pStats);
    closeTcpFile(tcpFile);
    TRACE("returning %ld\n", ret);
    return ret;
}

/******************************************************************
 *    GetNetworkParams (IPHLPAPI.@)
 *
 * PARAMS
 *  pFixedInfo [In/Out]
 *  pOutBufLen [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetNetworkParams(PFIXED_INFO pFixedInfo, PULONG pOutBufLen)
{
  DWORD ret, size, type;
  LONG regReturn;
  HKEY hKey;
  PIPHLP_RES_INFO resInfo;

  TRACE("pFixedInfo %p, pOutBufLen %p\n", pFixedInfo, pOutBufLen);
  if (!pOutBufLen)
    return ERROR_INVALID_PARAMETER;

  resInfo = getResInfo();
  if (!resInfo)
    return ERROR_OUTOFMEMORY;

  size = sizeof(FIXED_INFO) + (resInfo->riCount > 1 ? (resInfo->riCount-1) *
   sizeof(IP_ADDR_STRING) : 0);
  if (!pFixedInfo || *pOutBufLen < size) {
    *pOutBufLen = size;
    disposeResInfo( resInfo );
    return ERROR_BUFFER_OVERFLOW;
  }

  memset(pFixedInfo, 0, size);
  /* Check for DhcpHostname and DhcpDomain first */
  regReturn = RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                            "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",
                            0,
                            KEY_READ,
                            &hKey);
  if (regReturn == ERROR_SUCCESS) {
      /* Windows doesn't honor DHCP option 12 even if RFC requires it if it is returned by DHCP server! */
#if 0
      type = REG_SZ;
      size = sizeof(pFixedInfo->HostName);
      regReturn = RegQueryValueExA(hKey,
                                      "DhcpHostname",
                                      NULL,
                                      &type,
                                      (LPBYTE)pFixedInfo->HostName,
                                      &size);
      if (regReturn == ERROR_FILE_NOT_FOUND || (regReturn == ERROR_SUCCESS && size < 1))
      {
#endif
          type = REG_SZ;
          size = sizeof(pFixedInfo->HostName);
          regReturn = RegQueryValueExA(hKey,
                                          "Hostname",
                                          NULL,
                                          &type,
                                          (LPBYTE)pFixedInfo->HostName,
                                          &size);
#if 0
      }
#endif

      type = REG_SZ;
      size = sizeof(pFixedInfo->DomainName);
      regReturn = RegQueryValueExA(hKey,
                                      "DhcpDomain",
                                      NULL,
                                      &type,
                                      (LPBYTE)pFixedInfo->DomainName,
                                      &size);
      if (regReturn == ERROR_FILE_NOT_FOUND || (regReturn == ERROR_SUCCESS && size < 1))
      {
          type = REG_SZ;
          size = sizeof(pFixedInfo->DomainName);
          regReturn = RegQueryValueExA(hKey,
                                          "Domain",
                                          NULL,
                                          &type,
                                          (LPBYTE)pFixedInfo->DomainName,
                                          &size);
      }
      RegCloseKey(hKey);
  }

  TRACE("GetComputerNameExA: %s\n", pFixedInfo->DomainName);

  if (resInfo->riCount > 0) 
  {
    CopyMemory(&pFixedInfo->DnsServerList, resInfo->DnsList, sizeof(IP_ADDR_STRING));
    if (resInfo->riCount > 1)
    {
      IP_ADDR_STRING *pSrc = resInfo->DnsList->Next;
      IP_ADDR_STRING *pTarget = (struct _IP_ADDR_STRING*)((char*)pFixedInfo + sizeof(FIXED_INFO));

      pFixedInfo->DnsServerList.Next = pTarget;

      do
      {
        CopyMemory(pTarget, pSrc, sizeof(IP_ADDR_STRING));
        resInfo->riCount--;
        if (resInfo->riCount > 1)
        {
          pTarget->Next = (IP_ADDR_STRING*)((char*)pTarget + sizeof(IP_ADDR_STRING));
          pTarget = pTarget->Next;
          pSrc = pSrc->Next;
        }
        else
        {
          pTarget->Next = NULL;
          break;
        }
      }
      while(TRUE);
    }
    else
    {
      pFixedInfo->DnsServerList.Next = NULL;
    }
  }

  pFixedInfo->NodeType = HYBRID_NODETYPE;
  regReturn = RegOpenKeyExA(HKEY_LOCAL_MACHINE,
   "SYSTEM\\CurrentControlSet\\Services\\VxD\\MSTCP", 0, KEY_READ, &hKey);
  if (regReturn != ERROR_SUCCESS)
    regReturn = RegOpenKeyExA(HKEY_LOCAL_MACHINE,
     "SYSTEM\\CurrentControlSet\\Services\\NetBT\\Parameters", 0, KEY_READ,
     &hKey);
  if (regReturn == ERROR_SUCCESS)
  {
    DWORD size = sizeof(pFixedInfo->ScopeId);

    RegQueryValueExA(hKey, "ScopeID", NULL, NULL, (PBYTE)pFixedInfo->ScopeId, &size);
    RegCloseKey(hKey);
  }

  disposeResInfo( resInfo );
  /* FIXME: can check whether routing's enabled in /proc/sys/net/ipv4/ip_forward
     I suppose could also check for a listener on port 53 to set EnableDns */
  ret = NO_ERROR;
  TRACE("returning %ld\n", ret);

  return ret;
}


/******************************************************************
 *    GetNumberOfInterfaces (IPHLPAPI.@)
 *
 * PARAMS
 *  pdwNumIf [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetNumberOfInterfaces(PDWORD pdwNumIf)
{
  DWORD ret;

  TRACE("pdwNumIf %p\n", pdwNumIf);
  if (!pdwNumIf)
    ret = ERROR_INVALID_PARAMETER;
  else {
    *pdwNumIf = getNumInterfaces();
    ret = NO_ERROR;
  }
  TRACE("returning %ld\n", ret);
  return ret;
}


static DWORD GetOwnerModuleFromPidEntry(DWORD OwningPid, TCPIP_OWNER_MODULE_INFO_CLASS Class, PVOID Buffer, PDWORD pdwSize)
{
    HANDLE Process;
    DWORD FileLen, PathLen, Error;
    WCHAR File[MAX_PATH], Path[MAX_PATH];
    PTCPIP_OWNER_MODULE_BASIC_INFO BasicInfo;

    if (IsBadWritePtr(pdwSize, sizeof(DWORD)) ||
        IsBadWritePtr(Buffer, *pdwSize))
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (OwningPid == 0)
    {
        return ERROR_NOT_FOUND;
    }

    Process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, OwningPid);
    if (Process == NULL)
    {
        return GetLastError();
    }

    FileLen = GetModuleBaseNameW(Process, NULL, File, MAX_PATH);
    if (FileLen != 0)
    {
        PathLen = GetModuleFileNameExW(Process, NULL, Path, MAX_PATH);
        if (PathLen == 0)
        {
            CloseHandle(Process);
            return GetLastError();
        }

        /* Add NULL char */
        ++FileLen;
        ++PathLen;
        PathLen *= sizeof(WCHAR);
        FileLen *= sizeof(WCHAR);
    }
    else
    {
        Error = GetLastError();

        if (Error == ERROR_PARTIAL_COPY)
        {
            wcscpy(File, L"System");
            wcscpy(Path, L"System");

            PathLen = sizeof(L"System");
            FileLen = sizeof(L"System");
        }
        else
        {
            CloseHandle(Process);
            return Error;
        }
    }

    CloseHandle(Process);

    if (*pdwSize < sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + PathLen + FileLen)
    {
        *pdwSize = sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + PathLen + FileLen;
        return ERROR_INSUFFICIENT_BUFFER;
    }

    BasicInfo = Buffer;
    BasicInfo->pModuleName = (PVOID)((ULONG_PTR)BasicInfo + sizeof(TCPIP_OWNER_MODULE_BASIC_INFO));
    BasicInfo->pModulePath = (PVOID)((ULONG_PTR)BasicInfo->pModuleName + FileLen);
    wcscpy(BasicInfo->pModuleName, File);
    wcscpy(BasicInfo->pModulePath, Path);
    *pdwSize = sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + PathLen + FileLen;

    return NO_ERROR;
}

static DWORD GetOwnerModuleFromTagEntry(DWORD OwningPid, DWORD OwningTag, TCPIP_OWNER_MODULE_INFO_CLASS Class, PVOID Buffer, PDWORD pdwSize)
{
    UINT Size;
    HRESULT Res;
    HANDLE hAdvapi32;
    WCHAR SysDir[MAX_PATH];
    PTCPIP_OWNER_MODULE_BASIC_INFO BasicInfo;
    ULONG (NTAPI *_I_QueryTagInformation)(PVOID, DWORD, PVOID);
    struct
    {
        DWORD ProcessId;
        DWORD ServiceTag;
        DWORD TagType;
        PWSTR Buffer;
    } ServiceQuery;

    if (IsBadWritePtr(pdwSize, sizeof(DWORD)) ||
        IsBadWritePtr(Buffer, *pdwSize))
    {
        return ERROR_INVALID_PARAMETER;
    }

    /* First, secure (avoid injections) load advapi32.dll */
    Size = GetSystemDirectoryW(SysDir, MAX_PATH);
    if (Size == 0)
    {
        return GetLastError();
    }

    Res = StringCchCatW(&SysDir[Size], MAX_PATH - Size, L"\\advapi32.dll");
    if (FAILED(Res))
    {
        return Res;
    }

    hAdvapi32 = GetModuleHandleW(SysDir);
    if (hAdvapi32 == NULL)
    {
        return GetLastError();
    }

    /* Now, we'll query the service associated with the tag */
    _I_QueryTagInformation = (PVOID)GetProcAddress(hAdvapi32, "I_QueryTagInformation");
    if (_I_QueryTagInformation == NULL)
    {
        return GetLastError();
    }

    /* Set tag and PID for the query */
    ServiceQuery.ProcessId = OwningPid;
    ServiceQuery.ServiceTag = OwningTag;
    ServiceQuery.TagType = 0;
    ServiceQuery.Buffer = NULL;

    /* And query */
    Res = _I_QueryTagInformation(NULL, 1, &ServiceQuery);
    if (Res != ERROR_SUCCESS)
    {
        return Res;
    }

    /* Compute service name length */
    Size = wcslen(ServiceQuery.Buffer) * sizeof(WCHAR) + sizeof(UNICODE_NULL);

    /* We'll copy it twice, so make sure we have enough room */
    if (*pdwSize < sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + 2 * Size)
    {
        *pdwSize = sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + 2 * Size;
        LocalFree(ServiceQuery.Buffer);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    /* Copy back data */
    BasicInfo = Buffer;
    BasicInfo->pModuleName = (PVOID)((ULONG_PTR)BasicInfo + sizeof(TCPIP_OWNER_MODULE_BASIC_INFO));
    BasicInfo->pModulePath = (PVOID)((ULONG_PTR)BasicInfo->pModuleName + Size);
    wcscpy(BasicInfo->pModuleName, ServiceQuery.Buffer);
    wcscpy(BasicInfo->pModulePath, ServiceQuery.Buffer);
    *pdwSize = sizeof(TCPIP_OWNER_MODULE_BASIC_INFO) + 2 * Size;
    LocalFree(ServiceQuery.Buffer);

    return NO_ERROR;
}

/******************************************************************
 *    GetOwnerModuleFromTcpEntry (IPHLPAPI.@)
 *
 * Get data about the module that issued the context bind for a specific IPv4 TCP endpoint in a MIB table row
 *
 * PARAMS
 *  pTcpEntry [in]    pointer to a MIB_TCPROW_OWNER_MODULE structure
 *  Class [in]    	TCPIP_OWNER_MODULE_INFO_CLASS enumeration value
 *  Buffer [out]     	pointer a buffer containing a TCPIP_OWNER_MODULE_BASIC_INFO structure with the owner module data. 
 *  pdwSize [in, out]	estimated size of the structure returned in Buffer, in bytes
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: ERROR_INSUFFICIENT_BUFFER, ERROR_INVALID_PARAMETER, ERROR_NOT_ENOUGH_MEMORY
 * 	       ERROR_NOT_FOUND or ERROR_PARTIAL_COPY
 *
 * NOTES
 * The type of data returned in Buffer is indicated by the value of the Class parameter.
 */
DWORD WINAPI GetOwnerModuleFromTcpEntry(PMIB_TCPROW_OWNER_MODULE pTcpEntry, TCPIP_OWNER_MODULE_INFO_CLASS Class, PVOID Buffer, PDWORD pdwSize)
{
    /* If we have a service tag, that's a service connection */
    if (pTcpEntry->OwningModuleInfo[0] != 0)
    {
        return GetOwnerModuleFromTagEntry(pTcpEntry->dwOwningPid, (DWORD)(pTcpEntry->OwningModuleInfo[0]), Class, Buffer, pdwSize);
    }
    else
    {
        return GetOwnerModuleFromPidEntry(pTcpEntry->dwOwningPid, Class, Buffer, pdwSize);
    }
}

/******************************************************************
 *    GetOwnerModuleFromUdpEntry (IPHLPAPI.@)
 *
 * Get data about the module that issued the context bind for a specific IPv4 UDP endpoint in a MIB table row
 *
 * PARAMS
 *  pUdpEntry [in]    pointer to a MIB_UDPROW_OWNER_MODULE structure
 *  Class [in]    	TCPIP_OWNER_MODULE_INFO_CLASS enumeration value
 *  Buffer [out]     	pointer a buffer containing a TCPIP_OWNER_MODULE_BASIC_INFO structure with the owner module data. 
 *  pdwSize [in, out]	estimated size of the structure returned in Buffer, in bytes
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: ERROR_INSUFFICIENT_BUFFER, ERROR_INVALID_PARAMETER, ERROR_NOT_ENOUGH_MEMORY
 * 	       ERROR_NOT_FOUND or ERROR_PARTIAL_COPY
 *
 * NOTES
 * The type of data returned in Buffer is indicated by the value of the Class parameter.
 */
DWORD WINAPI GetOwnerModuleFromUdpEntry(PMIB_UDPROW_OWNER_MODULE pUdpEntry, TCPIP_OWNER_MODULE_INFO_CLASS Class, PVOID Buffer, PDWORD pdwSize)
{
    /* If we have a service tag, that's a service connection */
    if (pUdpEntry->OwningModuleInfo[0] != 0)
    {
        return GetOwnerModuleFromTagEntry(pUdpEntry->dwOwningPid, (DWORD)(pUdpEntry->OwningModuleInfo[0]), Class, Buffer, pdwSize);
    }
    else
    {
        return GetOwnerModuleFromPidEntry(pUdpEntry->dwOwningPid, Class, Buffer, pdwSize);
    }
}

/* A DNS server entry as Windows 10 answers it (measured): the address, the host mask and the address
 * itself as the context. */
static void FillNameServerEntry(IP_ADDR_STRING *Entry, PWCHAR Server)
{
  PCSTR Terminator;
  struct in_addr Address;

  WideCharToMultiByte(CP_ACP, 0, Server, -1, Entry->IpAddress.String, 16, NULL, NULL);
  Entry->IpAddress.String[15] = '\0';
  strcpy(Entry->IpMask.String, "255.255.255.255");
  if (NT_SUCCESS(RtlIpv4StringToAddressA(Entry->IpAddress.String, TRUE, &Terminator, &Address)))
    Entry->Context = Address.S_un.S_addr;
}

static void CreateNameServerListEnumNamesFunc( PWCHAR Interface, PWCHAR Server, PVOID Data)
{
  IP_ADDR_STRING *pNext;
  PNAME_SERVER_LIST_CONTEXT Context = (PNAME_SERVER_LIST_CONTEXT)Data;

  if (!Context->NumServers)
  {
    if (Context->uSizeAvailable >= Context->uSizeRequired)
    {
      FillNameServerEntry(&Context->pData->DnsServerList, Server);
      Context->pLastAddr = &Context->pData->DnsServerList;
    }
  }
  else
  {
     Context->uSizeRequired += sizeof(IP_ADDR_STRING);
     if (Context->uSizeAvailable >= Context->uSizeRequired)
     {
         pNext = (IP_ADDR_STRING*)(((char*)Context->pLastAddr) + sizeof(IP_ADDR_STRING));
         ZeroMemory(pNext, sizeof(IP_ADDR_STRING));
         FillNameServerEntry(pNext, Server);
         Context->pLastAddr->Next = pNext;
         Context->pLastAddr = pNext;
         pNext->Next = NULL;
     }
  }
  Context->NumServers++;
}

/******************************************************************
 *    GetPerAdapterInfo (IPHLPAPI.@)
 *
 * PARAMS
 *  IfIndex [In]
 *  pPerAdapterInfo [In/Out]
 *  pOutBufLen [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetPerAdapterInfo(ULONG IfIndex, PIP_PER_ADAPTER_INFO pPerAdapterInfo, PULONG pOutBufLen)
{
  HKEY hkey = NULL;
  DWORD dwSize, dwValue;
  const char *ifName;
  NAME_SERVER_LIST_CONTEXT Context;
  WCHAR keyname[200] = L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\";

  if (!pOutBufLen)
    return ERROR_INVALID_PARAMETER;

  /* Windows validates the index before looking at the buffer */
  ifName = getInterfaceNameByIndex(IfIndex);
  if (!ifName)
    return ERROR_NO_DATA;

  MultiByteToWideChar(CP_ACP, 0, ifName, -1, &keyname[62], sizeof(keyname)/sizeof(WCHAR) - 63);
  HeapFree(GetProcessHeap(), 0, (LPVOID)ifName);

  /* An adapter without a per-interface key (the loopback) is still valid: Windows answers it
   * like an adapter without settings (no DNS servers) instead of failing. */
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keyname, 0, KEY_READ, &hkey) != ERROR_SUCCESS)
    hkey = NULL;

  /* Windows asks for room for one IP_ADDR_STRING behind the structure, even without DNS servers */
  Context.NumServers = 0;
  Context.uSizeAvailable = pPerAdapterInfo ? *pOutBufLen : 0;
  Context.uSizeRequired = sizeof(IP_PER_ADAPTER_INFO) + sizeof(IP_ADDR_STRING);
  Context.pData = pPerAdapterInfo;
  Context.pLastAddr = NULL;

  if (Context.uSizeAvailable >= Context.uSizeRequired)
    ZeroMemory(pPerAdapterInfo, sizeof(IP_PER_ADAPTER_INFO));

  if (hkey)
    EnumNameServers(hkey, &keyname[62], &Context, CreateNameServerListEnumNamesFunc);

  if (Context.uSizeRequired > Context.uSizeAvailable)
  {
    *pOutBufLen = Context.uSizeRequired;
    if (hkey)
      RegCloseKey(hkey);
    return ERROR_BUFFER_OVERFLOW;
  }

  /* Windows (measured): automatic private addressing enabled unless configured off, not active */
  pPerAdapterInfo->AutoconfigEnabled = TRUE;
  pPerAdapterInfo->AutoconfigActive = FALSE;
  dwSize = sizeof(dwValue);
  if (hkey && RegQueryValueExW(hkey, L"IPAutoconfigurationEnabled", NULL, NULL, (LPBYTE)&dwValue, &dwSize) == ERROR_SUCCESS)
    pPerAdapterInfo->AutoconfigEnabled = dwValue != 0;

  if (hkey)
    RegCloseKey(hkey);
  return NOERROR;
}


/******************************************************************
 *    GetRTTAndHopCount (IPHLPAPI.@)
 *
 * PARAMS
 *  DestIpAddress [In]
 *  HopCount [In/Out]
 *  MaxHops [In]
 *  RTT [In/Out]
 *
 * RETURNS
 *  BOOL
 */
BOOL WINAPI GetRTTAndHopCount(IPAddr DestIpAddress, PULONG HopCount, ULONG MaxHops, PULONG RTT)
{
  TRACE("DestIpAddress 0x%08lx, HopCount %p, MaxHops %ld, RTT %p\n",
   DestIpAddress, HopCount, MaxHops, RTT);
  FIXME(":stub\n");
  return (BOOL) 0;
}


/******************************************************************
 *    GetTcpStatisticsEx (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *  dwFamily [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetTcpStatisticsEx(PMIB_TCPSTATS pStats, DWORD dwFamily)
{
    HANDLE tcpFile;
    DWORD ret;

    if (!pStats)
        return ERROR_INVALID_PARAMETER;

    if (dwFamily != AF_INET && dwFamily != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    /* IPv6 has counters of its own while the stack has IPv6 on; off it is answered as before */
    if (dwFamily == AF_INET6 && Ipv6GetTcpStatistics(pStats))
        return NO_ERROR;

    if (!NT_SUCCESS(openTcpFile(&tcpFile, FILE_READ_ATTRIBUTES)))
        return ERROR_NOT_SUPPORTED;

    TRACE("pStats %p\n", pStats);
    ret = getTCPStats(tcpFile, pStats);
    closeTcpFile(tcpFile);
    TRACE("returning %ld\n", ret);
    return ret;
}

/******************************************************************
 *    GetTcpStatistics (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetTcpStatistics(PMIB_TCPSTATS pStats)
{
    return GetTcpStatisticsEx(pStats, PF_INET);
}


/******************************************************************
 *    GetTcpTable (IPHLPAPI.@)
 *
 * Get the table of active TCP connections.
 *
 * PARAMS
 *  pTcpTable [Out]    buffer for TCP connections table
 *  pdwSize   [In/Out] length of output buffer
 *  bOrder    [In]     whether to order the table
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * NOTES
 *  If pdwSize is less than required, the function will return 
 *  ERROR_INSUFFICIENT_BUFFER, and *pdwSize will be set to 
 *  the required byte size.
 *  If bOrder is true, the returned table will be sorted, first by
 *  local address and port number, then by remote address and port
 *  number.
 */
DWORD WINAPI GetTcpTable(PMIB_TCPTABLE pTcpTable, PDWORD pdwSize, BOOL bOrder)
{
    return GetExtendedTcpTable(pTcpTable, pdwSize, bOrder, AF_INET, TCP_TABLE_BASIC_ALL, 0);
}


/******************************************************************
 *    GetTcpTable2 (IPHLPAPI.@)
 *
 * Get the table of TCP connections with the owning process and the offload state.
 *
 * PARAMS
 *  pTcpTable [Out]    buffer for the MIB_TCPTABLE2
 *  pdwSize   [In/Out] length of the output buffer
 *  bOrder    [In]     whether to order the table
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: ERROR_INSUFFICIENT_BUFFER (the size is set), ERROR_INVALID_PARAMETER
 *
 * NOTES
 *  The rows are those of GetExtendedTcpTable(TCP_TABLE_OWNER_PID_ALL); the stack has no connection
 *  offload, so the offload state is always TcpConnectionOffloadStateInHost.
 */
DWORD WINAPI GetTcpTable2(PMIB_TCPTABLE2 pTcpTable, PULONG pdwSize, BOOL bOrder)
{
    PMIB_TCPTABLE_OWNER_PID owner = NULL;
    DWORD ret, ownerSize = 0, size, i, tries;

    if (!pdwSize)
        return ERROR_INVALID_PARAMETER;

    /* the table can grow between the size query and the read */
    for (tries = 0; tries < 8; tries++)
    {
        ret = GetExtendedTcpTable(owner, &ownerSize, bOrder, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
        if (ret != ERROR_INSUFFICIENT_BUFFER)
            break;
        HeapFree(GetProcessHeap(), 0, owner);
        owner = HeapAlloc(GetProcessHeap(), 0, ownerSize);
        if (!owner)
            return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (ret != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, owner);
        return ret == ERROR_INSUFFICIENT_BUFFER ? ERROR_NOT_ENOUGH_MEMORY : ret;
    }

    size = FIELD_OFFSET(MIB_TCPTABLE2, table) + owner->dwNumEntries * sizeof(MIB_TCPROW2);
    if (size > *pdwSize || !pTcpTable)
    {
        *pdwSize = size;
        HeapFree(GetProcessHeap(), 0, owner);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    pTcpTable->dwNumEntries = owner->dwNumEntries;
    for (i = 0; i < owner->dwNumEntries; i++)
    {
        pTcpTable->table[i].dwState = owner->table[i].dwState;
        pTcpTable->table[i].dwLocalAddr = owner->table[i].dwLocalAddr;
        pTcpTable->table[i].dwLocalPort = owner->table[i].dwLocalPort;
        pTcpTable->table[i].dwRemoteAddr = owner->table[i].dwRemoteAddr;
        pTcpTable->table[i].dwRemotePort = owner->table[i].dwRemotePort;
        pTcpTable->table[i].dwOwningPid = owner->table[i].dwOwningPid;
        pTcpTable->table[i].dwOffloadState = TcpConnectionOffloadStateInHost;
    }
    *pdwSize = size;
    HeapFree(GetProcessHeap(), 0, owner);
    return NO_ERROR;
}


/******************************************************************
 *    GetUdp6Table (IPHLPAPI.@)
 *
 * The IPv6 UDP listeners (MIB_UDP6TABLE): the basic class of GetExtendedUdpTable(AF_INET6). With IPv6 off
 * ERROR_NOT_SUPPORTED (VERIFY ON ORACLE: Windows with IPv6 disabled)
 */
DWORD WINAPI GetUdp6Table(PMIB_UDP6TABLE Udp6Table, PULONG SizePointer, BOOL Order)
{
    DWORD Ret;

    if (!SizePointer)
        return ERROR_INVALID_PARAMETER;
    Ret = GetExtendedUdpTable(Udp6Table, SizePointer, Order, AF_INET6, UDP_TABLE_BASIC, 0);
    return (Ret == ERROR_INVALID_PARAMETER) ? ERROR_NOT_SUPPORTED : Ret;
}

/*
 * The rows of the IPv6 TCP table of GetExtendedTcpTable (the owner pid class), or NULL: IPv6 is off, and the
 * table is empty as before (the caller makes it so), or there was no memory.
 */
static PMIB_TCP6TABLE_OWNER_PID GetTcp6Rows(PBOOL Off)
{
    IPV6_STATE State;
    *Off = !Ipv6GetState(&State);
    if (*Off)
        return NULL;
    Ipv6FreeState(&State);
    return getTcp6Table();
}

/******************************************************************
 *    GetTcp6Table2 (IPHLPAPI.@)
 *
 * Get the table of IPv6 TCP connections and listeners, the rows GetExtendedTcpTable(AF_INET6) lists. While the stack
 * has IPv6 off there is none and the table is empty.
 */
DWORD WINAPI GetTcp6Table2(PMIB_TCP6TABLE2 pTcpTable, PULONG pdwSize, BOOL bOrder)
{
    PMIB_TCP6TABLE_OWNER_PID Ours;
    BOOL Off;
    DWORD i, Count, size;

    if (!pdwSize)
        return ERROR_INVALID_PARAMETER;

    Ours = GetTcp6Rows(&Off);
    if (!Off && !Ours)
        return ERROR_NOT_ENOUGH_MEMORY;
    Count = Ours ? Ours->dwNumEntries : 0;

    size = FIELD_OFFSET(MIB_TCP6TABLE2, table) + Count * sizeof(MIB_TCP6ROW2);
    if (size > *pdwSize || !pTcpTable)
    {
        *pdwSize = size;
        HeapFree(GetProcessHeap(), 0, Ours);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    pTcpTable->dwNumEntries = Count;
    for (i = 0; i < Count; i++)
    {
        const MIB_TCP6ROW_OWNER_PID *Row = &Ours->table[i];
        PMIB_TCP6ROW2 New = &pTcpTable->table[i];

        memset(New, 0, sizeof(*New));
        memcpy(&New->LocalAddr, Row->ucLocalAddr, sizeof(New->LocalAddr));
        New->dwLocalScopeId = Row->dwLocalScopeId;
        New->dwLocalPort = Row->dwLocalPort;
        memcpy(&New->RemoteAddr, Row->ucRemoteAddr, sizeof(New->RemoteAddr));
        New->dwRemoteScopeId = Row->dwRemoteScopeId;
        New->dwRemotePort = Row->dwRemotePort;
        New->State = Row->dwState;
        New->dwOwningPid = Row->dwOwningPid;
        New->dwOffloadState = TcpConnectionOffloadStateInHost;
    }
    if (bOrder && Count > 1)
        qsort(pTcpTable->table, Count, sizeof(MIB_TCP6ROW2), Tcp6Table2Sorter);
    *pdwSize = size;
    HeapFree(GetProcessHeap(), 0, Ours);
    return NO_ERROR;
}

/******************************************************************
 *    GetTcp6Table (IPHLPAPI.@)
 *
 * The same table as GetTcp6Table2, in the layout without the owner and the offload state.
 */
DWORD WINAPI GetTcp6Table(PMIB_TCP6TABLE pTcpTable, PULONG pdwSize, BOOL bOrder)
{
    PMIB_TCP6TABLE_OWNER_PID Ours;
    BOOL Off;
    DWORD i, Count, size;

    if (!pdwSize)
        return ERROR_INVALID_PARAMETER;

    Ours = GetTcp6Rows(&Off);
    if (!Off && !Ours)
        return ERROR_NOT_ENOUGH_MEMORY;
    Count = Ours ? Ours->dwNumEntries : 0;

    size = FIELD_OFFSET(MIB_TCP6TABLE, table) + Count * sizeof(MIB_TCP6ROW);
    if (size > *pdwSize || !pTcpTable)
    {
        *pdwSize = size;
        HeapFree(GetProcessHeap(), 0, Ours);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    pTcpTable->dwNumEntries = Count;
    for (i = 0; i < Count; i++)
    {
        const MIB_TCP6ROW_OWNER_PID *Row = &Ours->table[i];
        PMIB_TCP6ROW New = &pTcpTable->table[i];

        memset(New, 0, sizeof(*New));
        New->State = Row->dwState;
        memcpy(&New->LocalAddr, Row->ucLocalAddr, sizeof(New->LocalAddr));
        New->dwLocalScopeId = Row->dwLocalScopeId;
        New->dwLocalPort = Row->dwLocalPort;
        memcpy(&New->RemoteAddr, Row->ucRemoteAddr, sizeof(New->RemoteAddr));
        New->dwRemoteScopeId = Row->dwRemoteScopeId;
        New->dwRemotePort = Row->dwRemotePort;
    }
    if (bOrder && Count > 1)
        qsort(pTcpTable->table, Count, sizeof(MIB_TCP6ROW), Tcp6TableSorter2);
    *pdwSize = size;
    HeapFree(GetProcessHeap(), 0, Ours);
    return NO_ERROR;
}

/******************************************************************
 *    GetUdpStatisticsEx (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *  dwFamily [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetUdpStatisticsEx(PMIB_UDPSTATS pStats, DWORD dwFamily)
{
    HANDLE tcpFile;
    DWORD ret;

    if (!pStats)
        return ERROR_INVALID_PARAMETER;

    if (dwFamily != AF_INET && dwFamily != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    if (!NT_SUCCESS(openTcpFile(&tcpFile, FILE_READ_ATTRIBUTES)))
        return ERROR_NOT_SUPPORTED;

    TRACE("pStats %p\n", pStats);
    ret = getUDPStats(tcpFile, pStats);
    closeTcpFile(tcpFile);
    TRACE("returning %ld\n", ret);
    return ret;
}

/******************************************************************
 *    GetUdpStatistics (IPHLPAPI.@)
 *
 * PARAMS
 *  pStats [In/Out]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetUdpStatistics(PMIB_UDPSTATS pStats)
{
    return GetUdpStatisticsEx(pStats, PF_INET);
}


/******************************************************************
 *    GetUdpTable (IPHLPAPI.@)
 *
 * PARAMS
 *  pUdpTable [In/Out]
 *  pdwSize [In/Out]
 *  bOrder [In]
 *
 * RETURNS
 *  DWORD
 */
DWORD WINAPI GetUdpTable(PMIB_UDPTABLE pUdpTable, PDWORD pdwSize, BOOL bOrder)
{
    return GetExtendedUdpTable(pUdpTable, pdwSize, bOrder, AF_INET, UDP_TABLE_BASIC, 0);
}


/******************************************************************
 *    GetUniDirectionalAdapterInfo (IPHLPAPI.@)
 *
 * This is a Win98-only function to get information on "unidirectional"
 * adapters.  Since this is pretty nonsensical in other contexts, it
 * never returns anything.
 *
 * PARAMS
 *  pIPIfInfo   [Out] buffer for adapter infos
 *  dwOutBufLen [Out] length of the output buffer
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns ERROR_NOT_SUPPORTED.
 */
DWORD WINAPI GetUniDirectionalAdapterInfo(PIP_UNIDIRECTIONAL_ADAPTER_ADDRESS pIPIfInfo, PULONG dwOutBufLen)
{
  TRACE("pIPIfInfo %p, dwOutBufLen %p\n", pIPIfInfo, dwOutBufLen);
  /* a unidirectional adapter?? not bloody likely! */
  return ERROR_NOT_SUPPORTED;
}


/* The adapter map from GetInterfaceInfo names an adapter \DEVICE\TCPIP_{GUID}; the DHCP client API wants the bare {GUID}. */
static PCWSTR DhcpAdapterNameFromMap(PIP_ADAPTER_INDEX_MAP AdapterInfo)
{
  static const WCHAR Prefix[] = L"\\DEVICE\\TCPIP_";
  const SIZE_T PrefixLen = ARRAYSIZE(Prefix) - 1;

  if (_wcsnicmp(AdapterInfo->Name, Prefix, PrefixLen) == 0)
      return AdapterInfo->Name + PrefixLen;
  return AdapterInfo->Name;
}


/******************************************************************
 *    IpReleaseAddress (IPHLPAPI.@)
 *
 * Release an IP obtained through DHCP,
 *
 * PARAMS
 *  AdapterInfo [In] adapter to release IP address
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 */
DWORD WINAPI IpReleaseAddress(PIP_ADAPTER_INDEX_MAP AdapterInfo)
{
  DWORD Status, Version = 0;

  if (!AdapterInfo)
      return ERROR_INVALID_PARAMETER;

  /* Maybe we should do this in DllMain */
  if (DhcpCApiInitialize(&Version) != ERROR_SUCCESS)
      return ERROR_PROC_NOT_FOUND;

  Status = DhcpReleaseParameters((PWSTR)DhcpAdapterNameFromMap(AdapterInfo));

  DhcpCApiCleanup();

  return Status;
}


/******************************************************************
 *    IpRenewAddress (IPHLPAPI.@)
 *
 * Renew an IP obtained through DHCP.
 *
 * PARAMS
 *  AdapterInfo [In] adapter to renew IP address
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 */
DWORD WINAPI IpRenewAddress(PIP_ADAPTER_INDEX_MAP AdapterInfo)
{
  DWORD Status, Version = 0;

  if (!AdapterInfo)
      return ERROR_INVALID_PARAMETER;

  /* Maybe we should do this in DllMain */
  if (DhcpCApiInitialize(&Version) != ERROR_SUCCESS)
      return ERROR_PROC_NOT_FOUND;

  Status = DhcpAcquireParameters((PWSTR)DhcpAdapterNameFromMap(AdapterInfo));

  DhcpCApiCleanup();

  return Status;
}


/******************************************************************
 *    NotifyAddrChange (IPHLPAPI.@)
 *
 * Notify caller whenever the ip-interface map is changed.
 *
 * PARAMS
 *  Handle     [Out] handle usable in asynchronous notification
 *  overlapped [In]  overlapped structure that notifies the caller
 *
 * RETURNS
 *  Success: NO_ERROR (blocking form) or ERROR_IO_PENDING (overlapped form)
 *  Failure: error code from winerror.h
 *
 * NOTES
 *  With both parameters NULL the call blocks until the address table
 *  changes. With both set, the request is queued in tcpip.sys
 *  (IOCTL_IP_ADDCHANGE_NOTIFY_REQUEST), the call returns ERROR_IO_PENDING and
 *  the event of the OVERLAPPED is signalled on a change. *Handle receives the
 *  file handle of the request; it is owned by this DLL and stays valid (for
 *  GetOverlappedResult) until the same OVERLAPPED is registered or cancelled
 *  again after its request completed.
 */
static DWORD notify_change(PHANDLE Handle, LPOVERLAPPED overlapped, ULONG IoControl)
{
  UNICODE_STRING name;
  OBJECT_ATTRIBUTES attrs;
  IO_STATUS_BLOCK iosb;
  NTSTATUS status;
  HANDLE file;
  ADDR_NOTIFY *entry, **link;

  TRACE("(Handle %p, overlapped %p)\n", Handle, overlapped);

  if ((Handle == NULL) != (overlapped == NULL))
    return ERROR_INVALID_PARAMETER;

  if (!overlapped)
  {
    /* blocking form: a synchronous handle makes the IOCTL wait */
    status = openTcpFile(&file, FILE_READ_ATTRIBUTES);
    if (!NT_SUCCESS(status))
      return RtlNtStatusToDosError(status);
    status = NtDeviceIoControlFile(file, NULL, NULL, NULL, &iosb,
                                   IoControl,
                                   NULL, 0, NULL, 0);
    closeTcpFile(file);
    return NT_SUCCESS(status) ? NO_ERROR : RtlNtStatusToDosError(status);
  }

  /* asynchronous handle: the request stays pending in the driver */
  RtlInitUnicodeString(&name, L"\\Device\\Tcp");
  InitializeObjectAttributes(&attrs, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
  status = NtOpenFile(&file, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attrs, &iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
  if (!NT_SUCCESS(status))
    return RtlNtStatusToDosError(status);

  entry = HeapAlloc(GetProcessHeap(), 0, sizeof(*entry));
  if (!entry)
  {
    NtClose(file);
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  entry->Overlapped = overlapped;
  entry->File = file;

  EnterCriticalSection(&NotifyLock);

  /* a request of this OVERLAPPED that has completed has nothing left to release but its handle */
  for (link = &NotifyList; *link; )
  {
    ADDR_NOTIFY *old = *link;
    if (old->Overlapped == overlapped && (NTSTATUS)overlapped->Internal != STATUS_PENDING)
    {
      *link = old->Next;
      NtClose(old->File);
      HeapFree(GetProcessHeap(), 0, old);
    }
    else
      link = &old->Next;
  }

  overlapped->Internal = STATUS_PENDING;
  overlapped->InternalHigh = 0;
  status = NtDeviceIoControlFile(file, overlapped->hEvent, NULL, NULL,
                                 (PIO_STATUS_BLOCK)overlapped,
                                 IoControl,
                                 NULL, 0, NULL, 0);
  if (status == STATUS_PENDING)
  {
    entry->Next = NotifyList;
    NotifyList = entry;
  }
  LeaveCriticalSection(&NotifyLock);

  if (status != STATUS_PENDING)
  {
    NtClose(file);
    HeapFree(GetProcessHeap(), 0, entry);
    return NT_SUCCESS(status) ? NO_ERROR : RtlNtStatusToDosError(status);
  }

  *Handle = file;
  SetLastError(ERROR_IO_PENDING);
  return ERROR_IO_PENDING;
}


DWORD WINAPI NotifyAddrChange(PHANDLE Handle, LPOVERLAPPED overlapped)
{
  return notify_change(Handle, overlapped, IOCTL_IP_ADDCHANGE_NOTIFY_REQUEST);
}


/******************************************************************
 *    NotifyRouteChange (IPHLPAPI.@)
 *
 * Notify caller whenever the ip routing table is changed.
 *
 * PARAMS
 *  Handle     [Out] handle usable in asynchronous notification
 *  overlapped [In]  overlapped structure that notifies the caller
 *
 * RETURNS
 *  Success: NO_ERROR (blocking form) or ERROR_IO_PENDING (overlapped form)
 *  Failure: error code from winerror.h
 *
 * NOTES
 *  Like NotifyAddrChange, with the route change request of tcpip.sys
 *  (IOCTL_IP_ROUTECHANGE_NOTIFY_REQUEST). CancelIPChangeNotify cancels it too.
 */
DWORD WINAPI NotifyRouteChange(PHANDLE Handle, LPOVERLAPPED overlapped)
{
  return notify_change(Handle, overlapped, IOCTL_IP_ROUTECHANGE_NOTIFY_REQUEST);
}


/******************************************************************
 *    The Vista IP Helper table functions (IPHLPAPI.@)
 *
 * NOTES
 *  The interface and unicast address tables are in netio.c, the neighbour table (GetIpNetTable2) in neighbor2.c
 *  and the forward table (GetIpForwardTable2) in route2.c.
 */

DWORD WINAPI ConvertLengthToIpv4Mask(ULONG MaskLength, PULONG Mask)
{
  /* Windows faults on a NULL mask, this fails instead */
  if (!Mask)
    return ERROR_INVALID_PARAMETER;

  /* an out of range length also sets the mask to INADDR_NONE */
  if (MaskLength > 32)
  {
    *Mask = INADDR_NONE;
    return ERROR_INVALID_PARAMETER;
  }

  /* the mask is in network byte order */
  *Mask = MaskLength ? htonl(0xffffffffUL << (32 - MaskLength)) : 0;
  return NO_ERROR;
}

DWORD WINAPI ConvertIpv4MaskToLength(ULONG Mask, PUINT8 MaskLength)
{
  ULONG Host = ntohl(Mask);
  UINT8 Length = 0;

  /* Windows faults on a NULL length, this fails instead */
  if (!MaskLength)
    return ERROR_INVALID_PARAMETER;

  /* the mask is in network byte order, and only a run of one bits followed by zero bits is a mask */
  while (Host & 0x80000000UL)
  {
    Length++;
    Host <<= 1;
  }
  if (Host)
    return ERROR_INVALID_PARAMETER;

  *MaskLength = Length;
  return NO_ERROR;
}

/******************************************************************
 *    SendARP (IPHLPAPI.@)
 *
 * Send an ARP request.
 *
 * PARAMS
 *  DestIP     [In]     attempt to obtain this IP
 *  SrcIP      [In]     optional sender IP address
 *  pMacAddr   [Out]    buffer for the mac address
 *  PhyAddrLen [In/Out] length of the output buffer
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 */
DWORD WINAPI SendARP(IPAddr DestIP, IPAddr SrcIP, PULONG pMacAddr, PULONG PhyAddrLen)
{
  IPAddr IPs[2];
  ULONG Size;

  if (IsBadWritePtr(pMacAddr, sizeof(ULONG)) || IsBadWritePtr(PhyAddrLen, sizeof(ULONG)))
    return ERROR_INVALID_PARAMETER;

  IPs[0] = DestIP;
  IPs[1] = SrcIP;
  Size = sizeof(IPs);
  return TCPSendIoctl(INVALID_HANDLE_VALUE, IOCTL_QUERY_IP_HW_ADDRESS, IPs, &Size, pMacAddr, PhyAddrLen);
}


/******************************************************************
 *    SetIfEntry (IPHLPAPI.@)
 *
 * Set the administrative status of an interface.
 *
 * PARAMS
 *  pIfRow [In] dwAdminStatus member specifies the new status.
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns ERROR_NOT_SUPPORTED.
 */
DWORD WINAPI SetIfEntry(PMIB_IFROW pIfRow)
{
  FIXME("(pIfRow %p): stub\n", pIfRow);
  /* this is supposed to set an interface administratively up or down.
     Could do SIOCSIFFLAGS and set/clear IFF_UP, but, not sure I want to, and
     this sort of down is indistinguishable from other sorts of down (e.g. no
     link). */
  return ERROR_NOT_SUPPORTED;
}


/******************************************************************
 *    SetIpForwardEntry (IPHLPAPI.@)
 *
 * Modify an existing route.
 *
 * PARAMS
 *  pRoute [In] route with the new information
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 */
DWORD WINAPI SetIpForwardEntry(PMIB_IPFORWARDROW pRoute)
{
    return setIpForwardEntry( pRoute );
}


/******************************************************************
 *    SetIpNetEntry (IPHLPAPI.@)
 *
 * Modify an existing ARP entry.
 *
 * PARAMS
 *  pArpEntry [In] ARP entry with the new information
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 */
DWORD WINAPI SetIpNetEntry(PMIB_IPNETROW pArpEntry)
{
  HANDLE tcpFile;
  NTSTATUS status;
  TCP_REQUEST_SET_INFORMATION_EX_ARP_ENTRY req =
      TCP_REQUEST_SET_INFORMATION_INIT;
  TDIEntityID id;
  DWORD returnSize;
  PMIB_IPNETROW arpBuff;

  if (!pArpEntry)
      return ERROR_INVALID_PARAMETER;

  if (!NT_SUCCESS(openTcpFile( &tcpFile, FILE_READ_DATA | FILE_WRITE_DATA )))
      return ERROR_NOT_SUPPORTED;

  if (!NT_SUCCESS(getIpEntityByIfIndex( tcpFile, pArpEntry->dwIndex, &id )))
  {
      closeTcpFile(tcpFile);
      return ERROR_INVALID_PARAMETER;
  }

  req.Req.ID.toi_class = INFO_CLASS_PROTOCOL;
  req.Req.ID.toi_type = INFO_TYPE_PROVIDER;
  req.Req.ID.toi_id = IP_MIB_ARPTABLE_ENTRY_ID;
  req.Req.ID.toi_entity.tei_instance = id.tei_instance;
  req.Req.ID.toi_entity.tei_entity = AT_ENTITY;
  req.Req.BufferSize = sizeof(MIB_IPNETROW);
  arpBuff = (PMIB_IPNETROW)&req.Req.Buffer[0];

  RtlCopyMemory(arpBuff, pArpEntry, sizeof(MIB_IPNETROW));

  status = DeviceIoControl( tcpFile,
                            IOCTL_TCP_SET_INFORMATION_EX,
                            &req,
                            sizeof(req),
                            NULL,
                            0,
                            &returnSize,
                            NULL );

  closeTcpFile(tcpFile);

  if (status)
     return NO_ERROR;
  else
     return ERROR_INVALID_PARAMETER;
}


/******************************************************************
 *    SetIpStatistics (IPHLPAPI.@)
 *
 * Toggle IP forwarding and det the default TTL value.
 *
 * PARAMS
 *  pIpStats [In] IP statistics with the new information
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns NO_ERROR.
 */
DWORD WINAPI SetIpStatistics(PMIB_IPSTATS pIpStats)
{
  FIXME("(pIpStats %p): stub\n", pIpStats);
  return 0;
}


/******************************************************************
 *    SetIpTTL (IPHLPAPI.@)
 *
 * Set the default TTL value.
 *
 * PARAMS
 *  nTTL [In] new TTL value
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns NO_ERROR.
 */
DWORD WINAPI SetIpTTL(UINT nTTL)
{
  FIXME("(nTTL %d): stub\n", nTTL);
  return 0;
}


/******************************************************************
 *    SetTcpEntry (IPHLPAPI.@)
 *
 * Set the state of a TCP connection.
 *
 * PARAMS
 *  pTcpRow [In] specifies connection with new state
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns NO_ERROR.
 */
DWORD WINAPI SetTcpEntry(PMIB_TCPROW pTcpRow)
{
  PMIB_TCPTABLE table = NULL;
  DWORD ret, size = 0, i, tries;

  TRACE("pTcpRow %p\n", pTcpRow);
  /* the only state a row can be set to is DELETE_TCB (Windows Server 2022: anything else is a bad parameter) */
  if (!pTcpRow || pTcpRow->dwState != MIB_TCP_STATE_DELETE_TCB)
    return ERROR_INVALID_PARAMETER;

  ret = ERROR_INSUFFICIENT_BUFFER;
  for (tries = 0; tries < 3 && ret == ERROR_INSUFFICIENT_BUFFER; tries++) {
    free(table);
    table = size ? malloc(size) : NULL;
    if (size && !table)
      return ERROR_NOT_ENOUGH_MEMORY;
    ret = GetTcpTable(table, &size, FALSE);
  }
  if (ret == ERROR_NO_DATA || ret == NO_ERROR) {
    /* a connection that does not exist is ERROR_MR_MID_NOT_FOUND */
    ret = ERROR_MR_MID_NOT_FOUND;
    for (i = 0; table && i < table->dwNumEntries; i++) {
      if (table->table[i].dwLocalAddr == pTcpRow->dwLocalAddr && table->table[i].dwLocalPort == pTcpRow->dwLocalPort &&
          table->table[i].dwRemoteAddr == pTcpRow->dwRemoteAddr && table->table[i].dwRemotePort == pTcpRow->dwRemotePort) {
        /* the stack cannot end one connection: say so instead of reporting success */
        ret = ERROR_NOT_SUPPORTED;
        break;
      }
    }
  }
  free(table);
  return ret;
}


/******************************************************************
 *    UnenableRouter (IPHLPAPI.@)
 *
 * Decrement the IP-forwarding reference count. Turn off IP-forwarding
 * if it reaches zero.
 *
 * PARAMS
 *  pOverlapped     [In/Out] should be the same as in EnableRouter()
 *  lpdwEnableCount [Out]    optional, receives reference count
 *
 * RETURNS
 *  Success: NO_ERROR
 *  Failure: error code from winerror.h
 *
 * FIXME
 *  Stub, returns ERROR_NOT_SUPPORTED.
 */
DWORD WINAPI UnenableRouter(OVERLAPPED * pOverlapped, LPDWORD lpdwEnableCount)
{
  FIXME("(pOverlapped %p, lpdwEnableCount %p): stub\n", pOverlapped,
   lpdwEnableCount);
  return ERROR_NOT_SUPPORTED;
}

/*
 * @unimplemented
 */
DWORD WINAPI GetIpErrorString(IP_STATUS ErrorCode,PWCHAR Buffer,PDWORD Size)
{
    FIXME(":stub\n");
    return 0L;
}


/*
 * @unimplemented
 */
PIP_ADAPTER_ORDER_MAP WINAPI GetAdapterOrderMap(VOID)
{
    FIXME(":stub\n");
    return 0L;
}

#ifdef GetAdaptersAddressesV1
DWORD WINAPI DECLSPEC_HOTPATCH GetAdaptersAddresses(ULONG Family,ULONG Flags,PVOID Reserved,PIP_ADAPTER_ADDRESSES pAdapterAddresses,PULONG pOutBufLen)
{
    InterfaceIndexTable *indexTable;
    IFInfo ifInfo;
    int i;
    ULONG ret, requiredSize = 0;
    PIP_ADAPTER_ADDRESSES currentAddress;
    PUCHAR currentLocation;
    HANDLE tcpFile;

    if (!pOutBufLen) return ERROR_INVALID_PARAMETER;
    if (Reserved) return ERROR_INVALID_PARAMETER;

    indexTable = getInterfaceIndexTable();
    if (!indexTable)
        return ERROR_NOT_ENOUGH_MEMORY;

    ret = openTcpFile(&tcpFile, FILE_READ_ATTRIBUTES);
    if (!NT_SUCCESS(ret))
    {
        free(indexTable);
        return ERROR_NO_DATA;
    }

    for (i = indexTable->numIndexes; i >= 0; i--)
    {
        if (NT_SUCCESS(getIPAddrEntryForIf(tcpFile,
                                           NULL,
                                           indexTable->indexes[i],
                                           &ifInfo)))
        {
            /* The whole struct */
            requiredSize += sizeof(IP_ADAPTER_ADDRESSES);

            /* Friendly name */
            if (!(Flags & GAA_FLAG_SKIP_FRIENDLY_NAME))
                requiredSize += ifInfo.if_info.ent.if_descrlen + 1; //FIXME

            /* Adapter name */
            requiredSize += ifInfo.if_info.ent.if_descrlen + 1;

            /* Unicast address */
            if (!(Flags & GAA_FLAG_SKIP_UNICAST))
                requiredSize += sizeof(IP_ADAPTER_UNICAST_ADDRESS);

            /* FIXME: Implement multicast, anycast, and dns server stuff */

            /* FIXME: Implement dns suffix and description */
            requiredSize += 2 * sizeof(WCHAR);

            /* We're only going to implement what's required for XP SP0 */
        }
    }
    TRACE("size: %d, requiredSize: %d\n", *pOutBufLen, requiredSize);
    if (!pAdapterAddresses || *pOutBufLen < requiredSize)
    {
        *pOutBufLen = requiredSize;
        closeTcpFile(tcpFile);
        free(indexTable);
        return ERROR_BUFFER_OVERFLOW;
    }

    RtlZeroMemory(pAdapterAddresses, requiredSize);

    /* Let's set up the pointers */
    currentAddress = pAdapterAddresses;
    for (i = indexTable->numIndexes; i >= 0; i--)
    {
        if (NT_SUCCESS(getIPAddrEntryForIf(tcpFile,
                                           NULL,
                                           indexTable->indexes[i],
                                           &ifInfo)))
        {
            currentLocation = (PUCHAR)currentAddress + (ULONG_PTR)sizeof(IP_ADAPTER_ADDRESSES);

            /* FIXME: Friendly name */
            if (!(Flags & GAA_FLAG_SKIP_FRIENDLY_NAME))
            {
                currentAddress->FriendlyName = (PVOID)currentLocation;
                currentLocation += sizeof(WCHAR);
            }

            /* Adapter name */
            currentAddress->AdapterName = (PVOID)currentLocation;
            currentLocation += ifInfo.if_info.ent.if_descrlen + 1;

            /* Unicast address */
            if (!(Flags & GAA_FLAG_SKIP_UNICAST))
            {
                currentAddress->FirstUnicastAddress = (PVOID)currentLocation;
                currentLocation += sizeof(IP_ADAPTER_UNICAST_ADDRESS);
                currentAddress->FirstUnicastAddress->Address.lpSockaddr = (PVOID)currentLocation;
                currentLocation += sizeof(struct sockaddr);
            }

            /* FIXME: Implement multicast, anycast, and dns server stuff */

            /* FIXME: Implement dns suffix and description */
            currentAddress->DnsSuffix = (PVOID)currentLocation;
            currentLocation += sizeof(WCHAR);

            currentAddress->Description = (PVOID)currentLocation;
            currentLocation += sizeof(WCHAR);

            currentAddress->Next = (PVOID)currentLocation;
            /* Terminate the last address correctly */
            if(i==0)
                currentAddress->Next = NULL;

            /* We're only going to implement what's required for XP SP0 */

            currentAddress = currentAddress->Next;
        }
    }

    /* Now again, for real this time */

    currentAddress = pAdapterAddresses;
    for (i = indexTable->numIndexes; i >= 0; i--)
    {
        if (NT_SUCCESS(getIPAddrEntryForIf(tcpFile,
                                           NULL,
                                           indexTable->indexes[i],
                                           &ifInfo)))
        {
            /* Make sure we're not looping more than we hoped for */
            ASSERT(currentAddress);

            /* Alignment information */
            currentAddress->Length = sizeof(IP_ADAPTER_ADDRESSES);
            currentAddress->IfIndex = indexTable->indexes[i];

            /* Adapter name */
            memcpy(currentAddress->AdapterName, ifInfo.if_info.ent.if_descr, ifInfo.if_info.ent.if_descrlen);
            currentAddress->AdapterName[ifInfo.if_info.ent.if_descrlen] = '\0';

            if (!(Flags & GAA_FLAG_SKIP_UNICAST))
            {
                currentAddress->FirstUnicastAddress->Length = sizeof(IP_ADAPTER_UNICAST_ADDRESS);
                currentAddress->FirstUnicastAddress->Flags = 0; //FIXME
                currentAddress->FirstUnicastAddress->Next = NULL; //FIXME: Support more than one address per adapter
                currentAddress->FirstUnicastAddress->Address.lpSockaddr->sa_family = AF_INET;
                memcpy(currentAddress->FirstUnicastAddress->Address.lpSockaddr->sa_data,
                       &ifInfo.ip_addr.iae_addr,
                       sizeof(ifInfo.ip_addr.iae_addr));
                currentAddress->FirstUnicastAddress->Address.iSockaddrLength = sizeof(ifInfo.ip_addr.iae_addr) + sizeof(USHORT);
                currentAddress->FirstUnicastAddress->PrefixOrigin = IpPrefixOriginOther; //FIXME
                currentAddress->FirstUnicastAddress->SuffixOrigin = IpPrefixOriginOther; //FIXME
                currentAddress->FirstUnicastAddress->DadState = IpDadStatePreferred; //FIXME
                currentAddress->FirstUnicastAddress->ValidLifetime = 0xFFFFFFFF; //FIXME
                currentAddress->FirstUnicastAddress->PreferredLifetime = 0xFFFFFFFF; //FIXME
                currentAddress->FirstUnicastAddress->LeaseLifetime = 0xFFFFFFFF; //FIXME
            }

            /* FIXME: Implement multicast, anycast, and dns server stuff */
            currentAddress->FirstAnycastAddress = NULL;
            currentAddress->FirstMulticastAddress = NULL;
            currentAddress->FirstDnsServerAddress = NULL;

            /* FIXME: Implement dns suffix, description, and friendly name */
            currentAddress->DnsSuffix[0] = UNICODE_NULL;
            currentAddress->Description[0] = UNICODE_NULL;
            currentAddress->FriendlyName[0] = UNICODE_NULL;

            /* Physical Address */
            memcpy(currentAddress->PhysicalAddress, ifInfo.if_info.ent.if_physaddr, ifInfo.if_info.ent.if_physaddrlen);
            currentAddress->PhysicalAddressLength = ifInfo.if_info.ent.if_physaddrlen;

            /* Flags */
            currentAddress->Flags = 0; //FIXME

            /* MTU */
            currentAddress->Mtu = ifInfo.if_info.ent.if_mtu;

            /* Interface type */
            currentAddress->IfType = ifInfo.if_info.ent.if_type;

            /* Operational status */
            if(ifInfo.if_info.ent.if_operstatus >= IF_OPER_STATUS_CONNECTING)
                currentAddress->OperStatus = IfOperStatusUp;
            else
                currentAddress->OperStatus = IfOperStatusDown;

            /* We're only going to implement what's required for XP SP0 */

            /* Move to the next address */
            currentAddress = currentAddress->Next;
        }
    }

    closeTcpFile(tcpFile);
    free(indexTable);

    return NO_ERROR;
}
#endif

/******************************************************************
 *    CancelIPChangeNotify (IPHLPAPI.@)
 *
 * Cancel the notification requests registered with NotifyAddrChange for an OVERLAPPED.
 *
 * RETURNS
 *  TRUE if a pending request was cancelled; its event is signalled and the
 *  OVERLAPPED completes with ERROR_OPERATION_ABORTED. FALSE otherwise.
 */
BOOL WINAPI CancelIPChangeNotify(LPOVERLAPPED notifyOverlapped)
{
    ADDR_NOTIFY *entry, **link;
    IO_STATUS_BLOCK iosb;
    BOOL found = FALSE;

    if (!notifyOverlapped)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    EnterCriticalSection(&NotifyLock);
    for (link = &NotifyList; *link; )
    {
        entry = *link;
        if (entry->Overlapped != notifyOverlapped)
        {
            link = &entry->Next;
        }
        else if ((NTSTATUS)notifyOverlapped->Internal == STATUS_PENDING)
        {
            /* the request completes with STATUS_CANCELLED; its handle stays valid for GetOverlappedResult */
            if (NT_SUCCESS(NtDeviceIoControlFile(entry->File, NULL, NULL, NULL, &iosb,
                                                 IOCTL_IP_ADDCHANGE_CANCEL_REQUEST,
                                                 NULL, 0, NULL, 0)))
                found = TRUE;
            link = &entry->Next;
        }
        else
        {
            /* an earlier request that finished or was cancelled */
            *link = entry->Next;
            NtClose(entry->File);
            HeapFree(GetProcessHeap(), 0, entry);
        }
    }
    LeaveCriticalSection(&NotifyLock);

    if (!found)
        SetLastError(ERROR_INVALID_PARAMETER);
    return found;
}

#ifdef GetAdaptersAddressesV1
/*
 * @unimplemented
 */
DWORD WINAPI NhpAllocateAndGetInterfaceInfoFromStack(IP_INTERFACE_NAME_INFO **ppTable,PDWORD pdwCount,BOOL bOrder,HANDLE hHeap,DWORD dwFlags)
{
    FIXME(":stub\n");
    return 0L;
}
#endif

/*
 * @unimplemented
 */
DWORD WINAPI GetIcmpStatisticsEx(PMIB_ICMP_EX pStats,DWORD dwFamily)
{
    if (!pStats)
        return ERROR_INVALID_PARAMETER;

    if (dwFamily != AF_INET && dwFamily != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    /* ICMPv6 counts what the stack kept (Ipv6GetIcmpStatistics); the IPv4 stack keeps no ICMP counters (as
       GetIcmpStatistics, no counter is reported), and with IPv6 off neither does the IPv6 side */
    if (dwFamily == AF_INET6 && Ipv6GetIcmpStatistics(pStats))
        return NO_ERROR;

    memset(pStats, 0, sizeof(*pStats));
    return NO_ERROR;
}

DWORD WINAPI
SetIpForwardEntryToStack(PMIB_IPFORWARDROW pRoute)
{
    FIXME("SetIpForwardEntryToStack() stub\n");
    return 0L;
}

DWORD GetInterfaceNameInternal(_In_ const GUID * pInterfaceGUID,
                               _Out_writes_bytes_to_(*pOutBufLen, *pOutBufLen) PWCHAR pInterfaceName,
                               _Inout_ PULONG pOutBufLen)
{
    UNICODE_STRING GuidString;
    DWORD result, type;
    WCHAR szKeyName[2*MAX_PATH];
    HRESULT hr;
    HKEY hKey;

    if (pInterfaceGUID == NULL || pOutBufLen == NULL)
        return ERROR_INVALID_PARAMETER;

    result = RtlStringFromGUID(pInterfaceGUID, &GuidString);

    if (!NT_SUCCESS(result))
    {
        // failed to convert guid to string
        return RtlNtStatusToDosError(result);
    }

    hr = StringCbPrintfW(szKeyName, sizeof(szKeyName), L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection", GuidString.Buffer);
    RtlFreeUnicodeString(&GuidString);

    if (FAILED(hr))
    {
        // key name is too long
        return ERROR_BUFFER_OVERFLOW;
    }

    result = RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKeyName, 0, KEY_READ, &hKey);

    if (result != ERROR_SUCCESS)
    {
        // no adapter has this GUID: the name functions report it as a bad parameter
        return ERROR_INVALID_PARAMETER;
    }

    result = RegQueryValueExW(hKey, L"Name", NULL, &type, (PVOID)pInterfaceName, pOutBufLen);

    RegCloseKey(hKey);

    if (result == ERROR_MORE_DATA)
    {
        // the longest name and its terminator
        *pOutBufLen = MAX_INTERFACE_NAME_LEN * 2 + 2;
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    if (result != ERROR_SUCCESS || type != REG_SZ)
    {
        // failed to read adapter name
        return ERROR_NO_DATA;
    }
    return ERROR_SUCCESS;
}

DWORD WINAPI
NhGetInterfaceNameFromDeviceGuid(_In_ const GUID * pInterfaceGUID,
                                 _Out_writes_bytes_to_(*pOutBufLen, *pOutBufLen) PWCHAR pInterfaceName,
                                 _Inout_ PULONG pOutBufLen,
                                 DWORD dwUnknown4,
                                 DWORD dwUnknown5)
{
    /* The length is read first: a NULL pointer raises an access violation, as the callers of the system function see. */
    (void)*(volatile ULONG *)pOutBufLen;

    if (pInterfaceGUID == NULL)
        return ERROR_INVALID_PARAMETER;

    SetLastError(ERROR_SUCCESS);

    if (pInterfaceName == NULL)
        return ERROR_INVALID_PARAMETER;

    return GetInterfaceNameInternal(pInterfaceGUID, pInterfaceName, pOutBufLen);
}

DWORD WINAPI
NhGetInterfaceNameFromGuid(_In_ const GUID * pInterfaceGUID,
                           _Out_writes_bytes_to_(*pOutBufLen, *pOutBufLen) PWCHAR pInterfaceName,
                           _Inout_ PULONG pOutBufLen,
                           DWORD dwUnknown4,
                           DWORD dwUnknown5)
{
    /* As in NhGetInterfaceNameFromDeviceGuid: the length is read first, a NULL GUID or name is a bad parameter. */
    (void)*(volatile ULONG *)pOutBufLen;

    if (pInterfaceGUID == NULL)
        return ERROR_INVALID_PARAMETER;

    SetLastError(ERROR_SUCCESS);

    if (pInterfaceName == NULL)
        return ERROR_INVALID_PARAMETER;

    return GetInterfaceNameInternal(pInterfaceGUID, pInterfaceName, pOutBufLen);
}

DWORD WINAPI
NhGetGuidFromInterfaceName(_In_ PWCHAR pInterfaceName,
                           _Out_ GUID *pInterfaceGUID,
                           DWORD dwUnknown3,
                           DWORD dwUnknown4)
{
    WCHAR szGuidBuffer[45];
    UNICODE_STRING GuidString;
    HKEY hAdaptersKey = NULL, hAdapterKey = NULL, hConnectionKey = NULL;
    PWSTR pszNameBuffer = NULL;
    DWORD i, dwNameSize, dwValueSize;
    BOOL bFound = FALSE;
    DWORD result = ERROR_SUCCESS;

    result = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}", 0, KEY_READ, &hAdaptersKey);
    if (result != ERROR_SUCCESS)
    {
        // failed to find adapter entry
        return ERROR_NOT_FOUND;
    }

    for (i = 0; ; i++)
    {
        dwNameSize = ARRAYSIZE(szGuidBuffer);
        result = RegEnumKeyExW(hAdaptersKey,
                               i,
                               szGuidBuffer,
                               &dwNameSize,
                               NULL,
                               NULL,
                               NULL,
                               NULL);
        if (result != ERROR_SUCCESS)
            break;

        TRACE("Guid %S\n", szGuidBuffer);

        result = RegOpenKeyExW(hAdaptersKey, szGuidBuffer, 0, KEY_READ, &hAdapterKey);
        if (result == ERROR_SUCCESS)
        {
            result = RegOpenKeyExW(hAdapterKey, L"Connection", 0, KEY_READ, &hConnectionKey);
            if (result == ERROR_SUCCESS)
            {
                RegQueryValueExW(hConnectionKey, L"Name", NULL, NULL, NULL, &dwValueSize);
                pszNameBuffer = HeapAlloc(GetProcessHeap(), 0, dwValueSize);
                if (pszNameBuffer)
                {
                    RegQueryValueExW(hConnectionKey, L"Name", NULL, NULL, (PBYTE)pszNameBuffer, &dwValueSize);

                    TRACE("%S -- %S\n", pInterfaceName, pszNameBuffer);
                    if (_wcsnicmp(pInterfaceName, pszNameBuffer, wcslen(pszNameBuffer)) == 0)
                    {
                        TRACE("Found it!\n");
                        RtlInitUnicodeString(&GuidString, szGuidBuffer);
                        RtlGUIDFromString(&GuidString, pInterfaceGUID);

                        bFound = TRUE;
                    }

                    HeapFree(GetProcessHeap(), 0, pszNameBuffer);
                }

                RegCloseKey(hConnectionKey);
            }

            RegCloseKey(hAdapterKey);
        }

        if (bFound == TRUE)
            break;
    }

    RegCloseKey(hAdaptersKey);

    return bFound ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}
