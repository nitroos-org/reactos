/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     GetBestRoute and GetBestInterface answer what the stack chooses: the same route, interface and metric
 *              as the route table shows for the destination (a destination on the link, a destination behind the
 *              default route, the loopback address), the interface metric of the adapter is part of the answer, and a
 *              destination without any route is ERROR_NETWORK_UNREACHABLE; the source address does not pick the route. The default route and the metric are put back.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "Ipv6Common.h"

typedef struct
{
    USHORT Family;
    NET_LUID InterfaceLuid;
    ULONG InterfaceIndex;
    ULONG MaxReassemblySize;
    ULONG64 InterfaceIdentifier;
    ULONG MinRouterAdvertisementInterval;
    ULONG MaxRouterAdvertisementInterval;
    BOOLEAN AdvertisingEnabled;
    BOOLEAN ForwardingEnabled;
    BOOLEAN WeakHostSend;
    BOOLEAN WeakHostReceive;
    BOOLEAN UseAutomaticMetric;
    BOOLEAN UseNeighborUnreachabilityDetection;
    BOOLEAN ManagedAddressConfigurationSupported;
    BOOLEAN OtherStatefulConfigurationSupported;
    BOOLEAN AdvertiseDefaultRoute;
    ULONG RouterDiscoveryBehavior;
    ULONG DadTransmits;
    ULONG BaseReachableTime;
    ULONG RetransmitTime;
    ULONG PathMtuDiscoveryTimeout;
    ULONG LinkLocalAddressBehavior;
    ULONG LinkLocalAddressTimeout;
    ULONG ZoneIndices[16];
    ULONG SitePrefixLength;
    ULONG Metric;
    ULONG NlMtu;
    BOOLEAN Connected;
    BOOLEAN SupportsWakeUpPatterns;
    BOOLEAN SupportsNeighborDiscovery;
    BOOLEAN SupportsRouterDiscovery;
    ULONG ReachableTime;
    UCHAR TransmitOffload;
    UCHAR ReceiveOffload;
    BOOLEAN DisableDefaultRoutes;
} SIPIF_ROW;

typedef DWORD (WINAPI *PFN_ROW)(SIPIF_ROW *);

static PFN_ROW pGet, pSet;
static ULONG Index, Address, Mask, Gateway;
static ULONG LoopbackIndex;

static BOOL FindEnvironment(void)
{
    MIB_IPADDRTABLE *Addresses;
    MIB_IPFORWARDTABLE *Routes;
    ULONG Size = 0, i;

    GetIpAddrTable(NULL, &Size, FALSE);
    Addresses = malloc(Size);
    if (Addresses && GetIpAddrTable(Addresses, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addresses->dwNumEntries; i++)
        {
            const MIB_IPADDRROW *Row = &Addresses->table[i];

            if (Row->dwAddr == htonl(INADDR_LOOPBACK))
                LoopbackIndex = Row->dwIndex;
            else if (!Index && Row->dwAddr && Row->dwMask && Row->dwMask != INADDR_NONE &&
                     (ntohl(Row->dwAddr) >> 24) != 127 && (ntohl(Row->dwAddr) >> 16) != 0xa9fe)
            {
                Index = Row->dwIndex;
                Address = Row->dwAddr;
                Mask = Row->dwMask;
            }
        }
    }
    free(Addresses);
    if (!Index)
        return FALSE;

    Size = 0;
    GetIpForwardTable(NULL, &Size, FALSE);
    Routes = malloc(Size);
    if (Routes && GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Routes->dwNumEntries; i++)
            if (!Routes->table[i].dwForwardDest && !Routes->table[i].dwForwardMask &&
                Routes->table[i].dwForwardIfIndex == Index && !Gateway)
                Gateway = Routes->table[i].dwForwardNextHop;
    }
    free(Routes);
    return Gateway != 0;
}

/* The row of the route table with this destination and mask on the adapter */
static BOOL TableRow(ULONG Dest, ULONG RowMask, MIB_IPFORWARDROW *Out)
{
    MIB_IPFORWARDTABLE *Routes;
    ULONG Size = 0, i;
    BOOL Found = FALSE;

    GetIpForwardTable(NULL, &Size, FALSE);
    Routes = malloc(Size);
    if (Routes && GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Routes->dwNumEntries && !Found; i++)
        {
            if (Routes->table[i].dwForwardDest == Dest && Routes->table[i].dwForwardMask == RowMask &&
                Routes->table[i].dwForwardIfIndex == Index)
            {
                *Out = Routes->table[i];
                Found = TRUE;
            }
        }
    }
    free(Routes);
    return Found;
}

static void SetMetric(BOOLEAN Automatic, ULONG Metric)
{
    SIPIF_ROW Row;
    DWORD Error;

    memset(&Row, 0, sizeof(Row));
    Row.Family = AF_INET;
    Row.InterfaceIndex = Index;
    Error = pGet(&Row);
    ok(Error == NO_ERROR, "GetIpInterfaceEntry: %lu\n", Error);
    Row.UseAutomaticMetric = Automatic;
    if (!Automatic)
        Row.Metric = Metric;
    Row.SitePrefixLength = 0;
    Error = pSet(&Row);
    ok(Error == NO_ERROR, "SetIpInterfaceEntry: %lu\n", Error);
}

static void TestDefaultRoute(const char *When, ULONG ExpectedMetric)
{
    MIB_IPFORWARDROW Best, Default;
    DWORD Error, Interface = 0xdeadbeef;
    ULONG Dest = htonl(0x08080808);

    memset(&Best, 0xcc, sizeof(Best));
    Error = GetBestRoute(Dest, 0, &Best);
    ok(Error == NO_ERROR, "%s: GetBestRoute: %lu\n", When, Error);
    if (Error != NO_ERROR)
        return;
    ok(Best.dwForwardIfIndex == Index, "%s: interface %lu, expected %lu\n", When, Best.dwForwardIfIndex, Index);
    ok(Best.dwForwardDest == 0 && Best.dwForwardMask == 0, "%s: route %08lx/%08lx\n", When, Best.dwForwardDest,
       Best.dwForwardMask);
    ok(Best.dwForwardNextHop == Gateway, "%s: next hop %08lx, expected %08lx\n", When, Best.dwForwardNextHop, Gateway);
    ok(Best.dwForwardType == MIB_IPROUTE_TYPE_INDIRECT, "%s: type %lu\n", When, Best.dwForwardType);
    if (ExpectedMetric)
        ok(Best.dwForwardMetric1 == ExpectedMetric, "%s: metric %lu, expected %lu\n", When, Best.dwForwardMetric1,
           ExpectedMetric);
    ok(TableRow(0, 0, &Default), "%s: no default route in the table\n", When);
    ok(Best.dwForwardMetric1 == Default.dwForwardMetric1, "%s: metric %lu, the table shows %lu\n", When,
       Best.dwForwardMetric1, Default.dwForwardMetric1);

    Error = GetBestInterface(Dest, &Interface);
    ok(Error == NO_ERROR && Interface == Index, "%s: GetBestInterface %lu, interface %lu\n", When, Error, Interface);
}

static void TestOnLink(void)
{
    MIB_IPFORWARDROW Best, Subnet;
    DWORD Error, Interface = 0xdeadbeef;
    ULONG Dest = (Address & Mask) | (htonl(0x63) & ~Mask);

    if (Dest == Address || Dest == Gateway || (Dest & ~Mask) == 0 || (Dest | Mask) == INADDR_NONE)
        Dest = (Address & Mask) | (htonl(0x62) & ~Mask);
    memset(&Best, 0xcc, sizeof(Best));
    Error = GetBestRoute(Dest, 0, &Best);
    ok(Error == NO_ERROR, "on link: GetBestRoute: %lu\n", Error);
    if (Error != NO_ERROR)
        return;
    ok(Best.dwForwardIfIndex == Index, "on link: interface %lu\n", Best.dwForwardIfIndex);
    ok(Best.dwForwardMask == Mask && Best.dwForwardDest == (Address & Mask), "on link: route %08lx/%08lx\n",
       Best.dwForwardDest, Best.dwForwardMask);
    ok(Best.dwForwardType == MIB_IPROUTE_TYPE_DIRECT, "on link: type %lu\n", Best.dwForwardType);
    ok(TableRow(Address & Mask, Mask, &Subnet), "on link: no subnet route in the table\n");
    ok(Best.dwForwardMetric1 == Subnet.dwForwardMetric1, "on link: metric %lu, the table shows %lu\n",
       Best.dwForwardMetric1, Subnet.dwForwardMetric1);
    Error = GetBestInterface(Dest, &Interface);
    ok(Error == NO_ERROR && Interface == Index, "on link: GetBestInterface %lu, interface %lu\n", Error, Interface);

    /* the source address does not pick the route here: an address of the adapter and one that no interface has give the answer
       they give without a source */
    memset(&Best, 0xcc, sizeof(Best));
    Error = GetBestRoute(Dest, Address, &Best);
    ok(Error == NO_ERROR && Best.dwForwardIfIndex == Index, "on link with source: %lu, interface %lu\n", Error,
       Best.dwForwardIfIndex);
    memset(&Best, 0xcc, sizeof(Best));
    Error = GetBestRoute(Dest, htonl(0xc0000277) /* 192.0.2.119 */, &Best);
    ok(Error == NO_ERROR && Best.dwForwardIfIndex == Index && Best.dwForwardMask == Mask,
       "on link with a source that is not local: %lu, interface %lu mask %08lx\n", Error, Best.dwForwardIfIndex,
       Best.dwForwardMask);
}

static void TestLoopback(void)
{
    DWORD Error, Interface = 0xdeadbeef;

    if (!LoopbackIndex)
    {
        skip("no loopback interface\n");
        return;
    }
    Error = GetBestInterface(htonl(INADDR_LOOPBACK), &Interface);
    ok(Error == NO_ERROR, "loopback: %lu\n", Error);
    ok(Interface == LoopbackIndex, "loopback: interface %lu, expected %lu\n", Interface, LoopbackIndex);
}

static void TestUnreachable(void)
{
    MIB_IPFORWARDROW Default, Gone, Best, Again;
    DWORD Error, Interface = 0xdeadbeef;
    ULONG OldMetric;
    ULONG Dest = htonl(0x08080808);

    if (!TableRow(0, 0, &Default))
    {
        skip("no default route\n");
        return;
    }
    OldMetric = Default.dwForwardMetric1;
    Error = DeleteIpForwardEntry(&Default);
    ok(Error == NO_ERROR, "DeleteIpForwardEntry: %lu\n", Error);
    ok(!TableRow(0, 0, &Gone), "the default route is still in the table\n");

    memset(&Best, 0, sizeof(Best));
    Error = GetBestRoute(Dest, 0, &Best);
    ok(Error == ERROR_NETWORK_UNREACHABLE, "no route: GetBestRoute: %lu\n", Error);
    Error = GetBestInterface(Dest, &Interface);
    ok(Error == ERROR_NETWORK_UNREACHABLE, "no route: GetBestInterface: %lu\n", Error);
    ok(Interface == 0xdeadbeef, "no route: interface written as %lu\n", Interface);

    /* a destination on the link is still reachable */
    Error = GetBestInterface((Address & Mask) | (htonl(0x63) & ~Mask), &Interface);
    ok(Error == NO_ERROR && Interface == Index, "link without default route: %lu, interface %lu\n", Error, Interface);

    /* a metric of 0 is the metric of the interface, as the DHCP client makes the default route */
    Default.dwForwardMetric1 = 0;
    Error = CreateIpForwardEntry(&Default);
    ok(Error == NO_ERROR, "CreateIpForwardEntry: %lu\n", Error);
    ok(TableRow(0, 0, &Again), "the default route did not come back\n");
    if (TableRow(0, 0, &Again))
    {
        ok(Again.dwForwardNextHop == Default.dwForwardNextHop && Again.dwForwardMetric1 == OldMetric,
           "default route came back as %08lx metric %lu, was %08lx metric %lu\n", Again.dwForwardNextHop,
           Again.dwForwardMetric1, Default.dwForwardNextHop, OldMetric);
    }
}

START_TEST(GetBestRoute)
{
    SIPIF_ROW Row;
    MIB_IPFORWARDROW Default;
    ULONG Start;

    pGet = (PFN_ROW)Ipv6Proc("GetIpInterfaceEntry");
    pSet = (PFN_ROW)Ipv6Proc("SetIpInterfaceEntry");
    if (!pGet || !pSet)
    {
        skip("the IP Helper functions are missing\n");
        return;
    }
    if (!FindEnvironment())
    {
        skip("no adapter with a default route\n");
        return;
    }
    memset(&Row, 0, sizeof(Row));
    Row.Family = AF_INET;
    Row.InterfaceIndex = Index;
    if (pGet(&Row) != NO_ERROR || !Row.UseAutomaticMetric || !TableRow(0, 0, &Default))
    {
        skip("the interface metric is set by hand already\n");
        return;
    }
    Start = Default.dwForwardMetric1;
    trace("adapter %lu, address %08lx mask %08lx gateway %08lx, default metric %lu\n", Index, Address, Mask, Gateway,
          Start);

    TestDefaultRoute("automatic metric", 0);
    TestOnLink();
    TestLoopback();

    /* the interface metric is part of the answer: the route's own metric plus the interface metric */
    SetMetric(FALSE, 77);
    TestDefaultRoute("metric 77", Start - Row.Metric + 77);
    SetMetric(TRUE, 0);
    TestDefaultRoute("automatic again", Start);

    TestUnreachable();
    TestDefaultRoute("default route back", Start);
}
