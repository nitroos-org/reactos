/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DeleteIpForwardEntry removes the route of the row, not another route that has the same destination
 *              and the same next hop: of two routes to the same network with different masks the one with the
 *              mask of the row goes, in either order of creation, and a mask that matches no route removes nothing.
 *              A delete of a route that is not there is ERROR_NOT_FOUND, a route created twice and a route on an interface
 *              that does not exist are refused. The routes the test adds are all removed again.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <stdio.h>

#define TEST_NET 0x000200c0 /* 192.0.2.0 in network order */

static ULONG Index, Gateway;

static BOOL FindEnvironment(void)
{
    MIB_IPADDRTABLE *Addresses;
    MIB_IPFORWARDTABLE *Routes;
    ULONG Size = 0, i;

    GetIpAddrTable(NULL, &Size, FALSE);
    Addresses = malloc(Size);
    if (Addresses && GetIpAddrTable(Addresses, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addresses->dwNumEntries && !Index; i++)
        {
            const MIB_IPADDRROW *Row = &Addresses->table[i];

            if (Row->dwAddr && Row->dwMask && Row->dwMask != INADDR_NONE && (ntohl(Row->dwAddr) >> 24) != 127 &&
                (ntohl(Row->dwAddr) >> 16) != 0xa9fe)
                Index = Row->dwIndex;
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

static ULONG CountRoutes(ULONG Dest, ULONG Mask)
{
    MIB_IPFORWARDTABLE *Routes;
    ULONG Size = 0, i, Count = 0;

    GetIpForwardTable(NULL, &Size, FALSE);
    Routes = malloc(Size);
    if (Routes && GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Routes->dwNumEntries; i++)
            if (Routes->table[i].dwForwardDest == Dest && Routes->table[i].dwForwardMask == Mask)
                Count++;
    }
    free(Routes);
    return Count;
}

static ULONG CountAll(void)
{
    MIB_IPFORWARDTABLE *Routes;
    ULONG Size = 0, Count = 0;

    GetIpForwardTable(NULL, &Size, FALSE);
    Routes = malloc(Size);
    if (Routes && GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
        Count = Routes->dwNumEntries;
    free(Routes);
    return Count;
}

static void MakeRow(MIB_IPFORWARDROW *Row, ULONG PrefixLength)
{
    memset(Row, 0, sizeof(*Row));
    Row->dwForwardDest = TEST_NET;
    Row->dwForwardMask = htonl(0xffffffffUL << (32 - PrefixLength));
    Row->dwForwardPolicy = 0;
    Row->dwForwardNextHop = Gateway;
    Row->dwForwardIfIndex = Index;
    Row->dwForwardType = MIB_IPROUTE_TYPE_INDIRECT;
    Row->dwForwardProto = MIB_IPPROTO_NETMGMT;
    Row->dwForwardMetric1 = 30;
    Row->dwForwardMetric2 = 0xffffffff;
    Row->dwForwardMetric3 = 0xffffffff;
    Row->dwForwardMetric4 = 0xffffffff;
    Row->dwForwardMetric5 = 0xffffffff;
}

static void TestOrder(ULONG First, ULONG Second, ULONG Remove)
{
    MIB_IPFORWARDROW Rows[2], Wrong;
    ULONG Keep = Remove == First ? Second : First, Before = CountAll(), i;
    DWORD Error;

    MakeRow(&Rows[0], First);
    MakeRow(&Rows[1], Second);
    for (i = 0; i < 2; i++)
    {
        Error = CreateIpForwardEntry(&Rows[i]);
        ok(Error == NO_ERROR, "create /%lu: %lu\n", i ? Second : First, Error);
    }
    ok(CountAll() == Before + 2, "/%lu and /%lu added: %lu routes, was %lu\n", First, Second, CountAll(), Before);

    /* a mask that no route has removes nothing and says so */
    MakeRow(&Wrong, 16);
    Error = DeleteIpForwardEntry(&Wrong);
    ok(Error == ERROR_NOT_FOUND, "wrong mask: %lu, expected %lu\n", Error, (ULONG)ERROR_NOT_FOUND);
    ok(CountAll() == Before + 2, "wrong mask removed a route: %lu routes, expected %lu\n", CountAll(), Before + 2);

    MakeRow(&Wrong, Remove);
    Error = DeleteIpForwardEntry(&Wrong);
    ok(Error == NO_ERROR, "delete /%lu: %lu\n", Remove, Error);
    ok(CountRoutes(TEST_NET, Wrong.dwForwardMask) == 0, "/%lu is still in the table (created /%lu then /%lu)\n", Remove,
       First, Second);
    MakeRow(&Wrong, Keep);
    ok(CountRoutes(TEST_NET, Wrong.dwForwardMask) == 1, "/%lu is gone (created /%lu then /%lu, removed /%lu)\n", Keep,
       First, Second, Remove);

    Error = DeleteIpForwardEntry(&Wrong);
    ok(Error == NO_ERROR, "delete /%lu: %lu\n", Keep, Error);
    ok(CountAll() == Before, "routes left over: %lu, were %lu\n", CountAll(), Before);

    /* and the route that is gone is not there to delete */
    Error = DeleteIpForwardEntry(&Wrong);
    ok(Error == ERROR_NOT_FOUND, "delete of a route that is gone: %lu, expected %lu\n", Error, (ULONG)ERROR_NOT_FOUND);
}

static void TestErrors(void)
{
    MIB_IPFORWARDROW Row;
    DWORD Error;
    ULONG Before = CountAll();

    /* the same route twice: the second one is refused */
    MakeRow(&Row, 24);
    Error = CreateIpForwardEntry(&Row);
    ok(Error == NO_ERROR, "create: %lu\n", Error);
    Error = CreateIpForwardEntry(&Row);
    ok(Error != NO_ERROR, "the same route created twice: %lu\n", Error);
    ok(CountRoutes(TEST_NET, Row.dwForwardMask) == 1, "the route is in the table %lu times\n",
       CountRoutes(TEST_NET, Row.dwForwardMask));
    Error = DeleteIpForwardEntry(&Row);
    ok(Error == NO_ERROR, "delete: %lu\n", Error);

    /* an interface that does not exist */
    MakeRow(&Row, 24);
    Row.dwForwardIfIndex = 0x7ffffff0;
    Error = CreateIpForwardEntry(&Row);
    ok(Error != NO_ERROR, "create on an interface that does not exist: %lu\n", Error);
    Error = DeleteIpForwardEntry(&Row);
    ok(Error != NO_ERROR, "delete on an interface that does not exist: %lu\n", Error);
    ok(CountAll() == Before, "routes left over: %lu, were %lu\n", CountAll(), Before);
}

START_TEST(DeleteIpForwardEntry)
{
    if (!FindEnvironment())
    {
        skip("no adapter with a default route\n");
        return;
    }
    TestOrder(25, 24, 24);
    TestOrder(24, 25, 25);
    TestOrder(24, 25, 24);
    TestOrder(25, 24, 25);
    TestErrors();
}
