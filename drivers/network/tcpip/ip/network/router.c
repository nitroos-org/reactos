/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        network/router.c
 * PURPOSE:     IP routing subsystem
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 * NOTES:
 *   This file holds authoritative routing information.
 *   Information queries on the route table should be handled here.
 *   This information should always override the route cache info.
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "precomp.h"

#include <ipifcons.h>

LIST_ENTRY FIBListHead;
KSPIN_LOCK FIBLock;

/*
 * The automatic metric of an interface by its link speed. The table is the one Microsoft documents for Windows 10 and
 * later, for interfaces that are not wireless (Wi-Fi interfaces have a table of their own that is not implemented):
 * https://learn.microsoft.com/troubleshoot/windows-server/networking/automatic-metric-for-ipv4-routes
 */
ULONG
RouterAutomaticMetric(
    _In_ ULONGLONG BitsPerSecond)
{
    if (BitsPerSecond >= 100000000000ULL)
        return 5;
    if (BitsPerSecond >= 40000000000ULL)
        return 10;
    if (BitsPerSecond >= 10000000000ULL)
        return 15;
    if (BitsPerSecond >= 2000000000ULL)
        return 20;
    if (BitsPerSecond >= 200000000ULL)
        return 25;
    if (BitsPerSecond >= 80000000ULL)
        return 35;
    if (BitsPerSecond >= 20000000ULL)
        return 45;
    if (BitsPerSecond >= 4000000ULL)
        return 55;
    if (BitsPerSecond >= 500000ULL)
        return 65;
    return 75;
}

UINT
ProcessAutoMetric(
    _In_ PIP_INTERFACE Interface)
{
    /* The metric of the loopback interface (GetIpInterfaceEntry shows the same) */
    if (Interface == Loopback)
        return ROUTER_LOOPBACK_METRIC;

    if (Interface->Metric != 0)
        return Interface->Metric;

    /* Auto metric: the speed of the interface is in units of 100 bit/s (OID_GEN_LINK_SPEED) */
    return RouterAutomaticMetric((ULONGLONG)Interface->Speed * 100);
}


VOID
RouterDumpRoutes(VOID)
{
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    PNEIGHBOR_CACHE_ENTRY NCE;

    TI_DbgPrint(DEBUG_ROUTER,("Dumping Routes\n"));

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
	Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);

        NCE   = Current->Router;

	TI_DbgPrint(DEBUG_ROUTER,("Examining FIBE %x\n", Current));
	TI_DbgPrint(DEBUG_ROUTER,("... NetworkAddress %s\n", A2S(&Current->NetworkAddress)));
	TI_DbgPrint(DEBUG_ROUTER,("... NCE->Address . %s\n", A2S(&NCE->Address)));

	CurrentEntry = NextEntry;
    }

    TI_DbgPrint(DEBUG_ROUTER,("Dumping Routes ... Done\n"));
}

VOID FreeFIB(
    PVOID Object)
/*
 * FUNCTION: Frees an forward information base object
 * ARGUMENTS:
 *     Object = Pointer to an forward information base structure
 */
{
    ExFreePoolWithTag(Object, FIB_TAG);
}


VOID DestroyFIBE(
    PFIB_ENTRY FIBE)
/*
 * FUNCTION: Destroys an forward information base entry
 * ARGUMENTS:
 *     FIBE = Pointer to FIB entry
 * NOTES:
 *     The forward information base lock must be held when called
 */
{
    TI_DbgPrint(DEBUG_ROUTER, ("Called. FIBE (0x%X).\n", FIBE));

    /* Unlink the FIB entry from the list */
    RemoveEntryList(&FIBE->ListEntry);

    /* Its reference to the router's NCE (maybe the last one) */
    NBDereferenceNeighbor(FIBE->Router);

    /* And free the FIB entry */
    FreeFIB(FIBE);
}


VOID DestroyFIBEs(
    VOID)
/*
 * FUNCTION: Destroys all forward information base entries
 * NOTES:
 *     The forward information base lock must be held when called
 */
{
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;

    /* Search the list and remove every FIB entry we find */
    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
	Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);
        /* Destroy the FIB entry */
        DestroyFIBE(Current);
        CurrentEntry = NextEntry;
    }
}


UINT CountFIBs(PIP_INTERFACE IF) {
    UINT FibCount = 0;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    KIRQL OldIrql;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
        Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);
        if (Current->Router->Interface == IF)
	    FibCount++;
        CurrentEntry = NextEntry;
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    return FibCount;
}


/* Copies at most Capacity routes of IF: the FIB can grow after CountFIBs. Each copy references
   its router's NCE; the caller dereferences them (NBDereferenceNeighbor) */
UINT CopyFIBs( PIP_INTERFACE IF, PFIB_ENTRY Target, UINT Capacity ) {
    UINT FibCount = 0;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    KIRQL OldIrql;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead && FibCount < Capacity) {
        NextEntry = CurrentEntry->Flink;
	Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);
        if (Current->Router->Interface == IF)
        {
	    Target[FibCount] = *Current;
	    NBReferenceNeighbor(Current->Router);
	    FibCount++;
        }
        CurrentEntry = NextEntry;
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    return FibCount;
}


UINT CommonPrefixLength(
    PIP_ADDRESS Address1,
    PIP_ADDRESS Address2)
/*
 * FUNCTION: Computes the length of the longest prefix common to two addresses
 * ARGUMENTS:
 *     Address1 = Pointer to first address
 *     Address2 = Pointer to second address
 * NOTES:
 *     The two addresses must be of the same type
 * RETURNS:
 *     Length of longest common prefix
 */
{
    PUCHAR Addr1, Addr2;
    UINT Size;
    UINT i, j;
    UINT Bitmask;

    TI_DbgPrint(DEBUG_ROUTER, ("Called. Address1 (0x%X)  Address2 (0x%X).\n", Address1, Address2));

    /*TI_DbgPrint(DEBUG_ROUTER, ("Target  (%s) \n", A2S(Address1)));*/
    /*TI_DbgPrint(DEBUG_ROUTER, ("Adapter (%s).\n", A2S(Address2)));*/

    if (Address1->Type == IP_ADDRESS_V4)
        Size = sizeof(IPv4_RAW_ADDRESS);
    else
        Size = sizeof(IPv6_RAW_ADDRESS);

    Addr1 = (PUCHAR)&Address1->Address.IPv4Address;
    Addr2 = (PUCHAR)&Address2->Address.IPv4Address;

    /* Find first non-matching byte */
    for (i = 0; i < Size && Addr1[i] == Addr2[i]; i++);
    if( i == Size ) return 8 * i;

    /* Find first non-matching bit */
    Bitmask = 0x80;
    for (j = 0; (Addr1[i] & Bitmask) == (Addr2[i] & Bitmask); j++)
        Bitmask >>= 1;

    TI_DbgPrint(DEBUG_ROUTER, ("Returning %d\n", 8 * i + j));

    return 8 * i + j;
}


PFIB_ENTRY RouterAddRoute(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PNEIGHBOR_CACHE_ENTRY Router,
    UINT Metric)
/* The route has Metric of its own, on top of the metric of its interface (RouterAddRouteEx) */
{
    return RouterAddRouteEx(NetworkAddress, Netmask, Router, Metric, FALSE);
}

PFIB_ENTRY RouterAddRouteEx(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PNEIGHBOR_CACHE_ENTRY Router,
    UINT Metric,
    BOOLEAN Fixed)
/*
 * FUNCTION: Adds a route to the Forward Information Base (FIB)
 * ARGUMENTS:
 *     NetworkAddress = Pointer to address of network
 *     Netmask        = Pointer to netmask of network
 *     Router         = Pointer to NCE of router to use
 *     Metric         = Fixed: the cost of this route. Otherwise the part of the cost that belongs to the route, which
 *                      is added to the metric of its interface (automatic by link speed unless set) and follows it
 *     Fixed          = The cost was given with the route and stays when the metric of the interface changes
 * RETURNS:
 *     Pointer to FIB entry if the route was added, NULL if not
 * NOTES:
 *     The FIB entry copies NetworkAddress and Netmask and takes its own
 *     reference to the router's NCE. No route is added through an NCE
 *     of an unregistered interface
 */
{
    PFIB_ENTRY FIBE;
    KIRQL OldIrql;

    TI_DbgPrint(DEBUG_ROUTER, ("Called. NetworkAddress (0x%X)  Netmask (0x%X) "
        "Router (0x%X)  Metric (%d).\n", NetworkAddress, Netmask, Router, Metric));

    TI_DbgPrint(DEBUG_ROUTER, ("NetworkAddress (%s)  Netmask (%s)  Router (%s).\n",
			       A2S(NetworkAddress),
			       A2S(Netmask),
			       A2S(&Router->Address)));

    FIBE = ExAllocatePoolWithTag(NonPagedPool, sizeof(FIB_ENTRY), FIB_TAG);
    if (!FIBE) {
        TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
        return NULL;
    }

    RtlCopyMemory( &FIBE->NetworkAddress, NetworkAddress,
		   sizeof(FIBE->NetworkAddress) );
    RtlCopyMemory( &FIBE->Netmask, Netmask,
		   sizeof(FIBE->Netmask) );
    FIBE->Router         = Router;
    FIBE->Fixed          = Fixed;
    FIBE->Own            = Fixed ? 0 : Metric;
    FIBE->Metric         = Metric;

    /* Add FIB to the forward information base. RouterRemoveRoutesForInterface takes the lock
       after the interface was unregistered: it finds the route if the flag was clear here */
    TcpipAcquireSpinLock(&FIBLock, &OldIrql);
    if (Router->Interface->Unbound)
    {
        TcpipReleaseSpinLock(&FIBLock, OldIrql);
        FreeFIB(FIBE);
        return NULL;
    }
    if (!Fixed)
        FIBE->Metric = Metric + ProcessAutoMetric(Router->Interface);   /* with the metric of the interface now */
    NBReferenceNeighbor(Router);
    InsertTailList(&FIBListHead, &FIBE->ListEntry);
    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    RouteChangeNotify4();

    return FIBE;
}


VOID RouterReplaceRouter(
    PNEIGHBOR_CACHE_ENTRY OldRouter,
    PNEIGHBOR_CACHE_ENTRY NewRouter)
/*
 * FUNCTION: Makes the routes through an NCE use another one
 * ARGUMENTS:
 *     OldRouter = NCE that left the neighbor cache (NBRemoveNeighbor)
 *     NewRouter = NCE that replaces it in the cache, for the same address
 * NOTES:
 *     A route keeps its router's NCE: one out of the cache is never resolved or
 *     updated again, so the routes through it would go nowhere (an unresolved
 *     one takes no packets). The caller holds a reference to both
 */
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PFIB_ENTRY Current;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    for (CurrentEntry = FIBListHead.Flink;
         CurrentEntry != &FIBListHead;
         CurrentEntry = CurrentEntry->Flink)
    {
        Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);
        if (Current->Router == OldRouter)
        {
            NBReferenceNeighbor(NewRouter);
            Current->Router = NewRouter;
            NBDereferenceNeighbor(OldRouter);
        }
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);
}


PNEIGHBOR_CACHE_ENTRY RouterGetRoute(PIP_ADDRESS Destination)
{
    return RouterGetRouteEx(Destination, NULL, NULL);
}

PNEIGHBOR_CACHE_ENTRY RouterGetRouteEx(PIP_ADDRESS Destination, PIP_INTERFACE Only, PFIB_ENTRY Row)
/*
 * FUNCTION: Finds a router to use to get to Destination
 * ARGUMENTS:
 *     Destination = Pointer to destination address (NULL means don't care)
 *     Only        = Only the routes out of this interface are looked at (NULL: all of them)
 *     Row         = Receives the network, mask and metric of the route that was chosen (NULL: not wanted)
 * RETURNS:
 *     Pointer to NCE for router, NULL if none was found
 * NOTES:
 *     If found the NCE is referenced (NBDereferenceNeighbor)
 */
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    UCHAR State;
    UINT Length, MaskLength, BestMaskLength = 0, BestMetric = 0;
    BOOLEAN Better, Usable, Resolved, BestUsable = FALSE, BestResolved = FALSE;
    PNEIGHBOR_CACHE_ENTRY NCE, BestNCE = NULL;
    PFIB_ENTRY BestFib = NULL;

    TI_DbgPrint(DEBUG_ROUTER, ("Called. Destination (0x%X)\n", Destination));

    TI_DbgPrint(DEBUG_ROUTER, ("Destination (%s)\n", A2S(Destination)));

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
	    Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);

        NCE   = Current->Router;
        State = NCE->State;

        if (Only && NCE->Interface != Only) {
            CurrentEntry = NextEntry;
            continue;
        }

	Length = CommonPrefixLength(Destination, &Current->NetworkAddress);
	MaskLength = AddrCountPrefixBits(&Current->Netmask);

	TI_DbgPrint(DEBUG_ROUTER,("This-Route: %s (Sharing %d bits)\n",
				  A2S(&NCE->Address), Length));

	/* One ranking decides, whatever the order of the routes: the longer prefix; then a route over a link that is up
	   (a cable that is out takes no traffic while another route to the same prefix works); then one whose router
	   is resolved; then the lower metric; then the route that was added first (as GetBestRoute2 chooses). */
	if (Length >= MaskLength) {
	    ULONG IfStatus;

	    GetInterfaceConnectionStatus(NCE->Interface, &IfStatus);
	    Usable = IfStatus == MIB_IF_OPER_STATUS_OPERATIONAL;
	    Resolved = !(State & NUD_STALE) && !(State & NUD_INCOMPLETE);

	    if (!BestNCE)
	        Better = TRUE;
	    else if (MaskLength != BestMaskLength)
	        Better = MaskLength > BestMaskLength;
	    else if (Usable != BestUsable)
	        Better = Usable;
	    else if (Resolved != BestResolved)
	        Better = Resolved;
	    else
	        Better = Current->Metric < BestMetric;

	    if (Better) {
	        /* This seems to be a better router */
	        BestNCE    = NCE;
	        BestMaskLength = MaskLength;
	        BestUsable = Usable;
	        BestResolved = Resolved;
	        BestMetric = Current->Metric;
	        BestFib = Current;
	        TI_DbgPrint(DEBUG_ROUTER,("Route selected\n"));
	    }
	}

        CurrentEntry = NextEntry;
    }

    if( BestNCE )
        NBReferenceNeighbor(BestNCE);

    if (Row) {
        RtlZeroMemory(Row, sizeof(*Row));
        if (BestFib) {
            Row->NetworkAddress = BestFib->NetworkAddress;
            Row->Netmask = BestFib->Netmask;
            Row->Metric = BestFib->Metric;
        }
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    if( BestNCE ) {
	TI_DbgPrint(DEBUG_ROUTER,("Routing to %s\n", A2S(&BestNCE->Address)));
    } else {
	TI_DbgPrint(DEBUG_ROUTER,("Packet won't be routed\n"));
    }

    return BestNCE;
}

PNEIGHBOR_CACHE_ENTRY RouteGetRouteToDestination(PIP_ADDRESS Destination)
/*
 * FUNCTION: Locates an RCN describing a route to a destination address
 * ARGUMENTS:
 *     Destination = Pointer to destination address to find route to
 *     RCN         = Address of pointer to an RCN
 * RETURNS:
 *     Status of operation
 * NOTES:
 *     The NCE is referenced for the caller. The caller is responsible
 *     for dereferencing it after use (NBDereferenceNeighbor)
 */
{
    PNEIGHBOR_CACHE_ENTRY NCE = NULL;
    PIP_INTERFACE Interface;

    TI_DbgPrint(DEBUG_RCACHE, ("Called. Destination (0x%X)\n", Destination));

    TI_DbgPrint(DEBUG_RCACHE, ("Destination (%s)\n", A2S(Destination)));

#if 0
    TI_DbgPrint(MIN_TRACE, ("Displaying tree (before).\n"));
    PrintTree(RouteCache);
#endif

    /* Check if the destination is on-link */
    Interface = FindOnLinkInterface(Destination);
    if (Interface) {
	/* The destination address is on-link. Check our neighbor cache */
	NCE = NBFindOrCreateNeighbor(Interface, Destination, FALSE);
	IPDereferenceInterface(Interface);
    } else {
	/* Destination is not on any subnets we're on. Find a router to use */
	NCE = RouterGetRoute(Destination);
    }

    if( NCE )
	TI_DbgPrint(DEBUG_ROUTER,("Interface->MTU: %d\n", NCE->Interface->MTU));

    return NCE;
}

/*
 * The route a datagram to Destination takes, as the stack chooses it (RouteGetRouteToDestination): the interface whose subnet
 * holds the destination, else the best route of the table (RouterGetRoute). With Only (the interface of a source address)
 * the routes out of that interface alone are looked at. The answer is the row of the route table: its network and mask,
 * the router (the address of the interface for a route to a subnet on the link), the interface and the metric.
 */
NTSTATUS RouterLookupRoute(PIP_ADDRESS Destination, PIP_INTERFACE Only, struct IPROUTE_ENTRY *Out)
{
    PIP_INTERFACE OnLink = NULL;
    PNEIGHBOR_CACHE_ENTRY NCE;
    FIB_ENTRY Row;

    RtlZeroMemory(Out, sizeof(*Out));

    if (!Only)
        OnLink = FindOnLinkInterface(Destination);

    NCE = RouterGetRouteEx(Destination, Only ? Only : OnLink, &Row);
    if (!NCE && OnLink)
        NCE = RouterGetRouteEx(Destination, NULL, &Row);
    if (OnLink)
        IPDereferenceInterface(OnLink);
    if (!NCE)
        return STATUS_NETWORK_UNREACHABLE;

    Out->Dest = Row.NetworkAddress.Address.IPv4Address;
    Out->Mask = Row.Netmask.Address.IPv4Address;
    Out->Gw = NCE->Address.Address.IPv4Address;
    Out->Index = NCE->Interface->Index;
    Out->Metric1 = Row.Metric;
    Out->Type = TDI_ADDRESS_TYPE_IP;
    NBDereferenceNeighbor(NCE);
    return STATUS_SUCCESS;
}

/* The interface with this index (referenced), or NULL */
static
PIP_INTERFACE
RouteReferenceInterfaceByIndex(ULONG IfIndex)
{
    PIP_INTERFACE Found = NULL;
    KIRQL OldIrql;
    IF_LIST_ITER(CurrentIF);

    TcpipAcquireSpinLock(&InterfaceListLock, &OldIrql);
    ForEachInterface(CurrentIF) {
        if (CurrentIF->Index == IfIndex)
        {
            IPReferenceInterface(CurrentIF);
            Found = CurrentIF;
            break;
        }
    } EndFor(CurrentIF);
    TcpipReleaseSpinLock(&InterfaceListLock, OldIrql);

    return Found;
}

/*
 * The neighbour an IPv4 datagram to a multicast group goes to: the group itself on one interface (its Ethernet address,
 * NBFindOrCreateNeighbor), never a router. The interface is the one the socket chose (IP_MULTICAST_IF: IfIndex), else
 * that of the socket's own unicast address (Bound), else that of the route to the group (the default route), else
 * the default interface. Referenced for the caller (NBDereferenceNeighbor); NULL when there is no such interface.
 */
PNEIGHBOR_CACHE_ENTRY RouteGetMulticastNeighbor(PIP_ADDRESS Group, ULONG IfIndex, PIP_ADDRESS Bound)
{
    PIP_INTERFACE Interface = NULL;
    PNEIGHBOR_CACHE_ENTRY NCE;

    if (IfIndex)
    {
        Interface = RouteReferenceInterfaceByIndex(IfIndex);
        if (!Interface)
            return NULL;
    }
    else if (Bound && Bound->Type == IP_ADDRESS_V4 && !AddrIsUnspecified(Bound))
    {
        Interface = AddrLocateInterface(Bound);
    }

    if (!Interface)
    {
        NCE = RouterGetRoute(Group);
        if (NCE)
        {
            Interface = NCE->Interface;
            IPReferenceInterface(Interface);
            NBDereferenceNeighbor(NCE);
        }
        else
        {
            Interface = IPReferenceDefaultInterface();
        }
    }
    if (!Interface)
        return NULL;

    NCE = NBFindOrCreateNeighbor(Interface, Group, TRUE);
    IPDereferenceInterface(Interface);
    return NCE;
}

VOID RouterRemoveRoutesForInterface(PIP_INTERFACE Interface)
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;

    BOOLEAN Removed = FALSE;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
        Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);

        if (Interface == Current->Router->Interface)
        {
            DestroyFIBE(Current);
            Removed = TRUE;
        }

        CurrentEntry = NextEntry;
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    if (Removed)
        RouteChangeNotify4();
}

VOID RouterUpdateMetricsForInterface(PIP_INTERFACE Interface)
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PFIB_ENTRY Current;
    UINT Metric;
    BOOLEAN Changed = FALSE;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);
    /* Read under the lock, with the routes it is given to */
    Metric = ProcessAutoMetric(Interface);
    for (CurrentEntry = FIBListHead.Flink; CurrentEntry != &FIBListHead; CurrentEntry = CurrentEntry->Flink)
    {
        Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);
        if (Interface == Current->Router->Interface && !Current->Fixed && Current->Metric != Current->Own + Metric)
        {
            Current->Metric = Current->Own + Metric;
            Changed = TRUE;
        }
    }
    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    if (Changed)
        RouteChangeNotify4();
}

NTSTATUS RouterRemoveRoute(PIP_ADDRESS Target, PIP_ADDRESS Netmask, PIP_ADDRESS Router, PIP_INTERFACE Interface)
/*
 * FUNCTION: Removes a route from the Forward Information Base (FIB)
 * ARGUMENTS:
 *     Target:    The machine or network targeted by the route
 *     Netmask:   The mask of the route
 *     Router:    The router used to pass the packet to the destination
 *     Interface: The interface the route goes out of
 *
 * Searches the FIB and removes a route matching all of the indicated parameters: two interfaces can have a router
 * with the same address (two networks that both use 10.0.2.2), and the same network can be routed with different masks.
 */
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    BOOLEAN Found = FALSE;
    PNEIGHBOR_CACHE_ENTRY NCE;

    TI_DbgPrint(DEBUG_ROUTER, ("Called\n"));
    TI_DbgPrint(DEBUG_ROUTER, ("Deleting Route From: %s\n", A2S(Router)));
    TI_DbgPrint(DEBUG_ROUTER, ("                 To: %s\n", A2S(Target)));

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    RouterDumpRoutes();

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
	Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);

        NCE   = Current->Router;

	if( AddrIsEqual( &Current->NetworkAddress, Target ) &&
	    AddrIsEqual( &Current->Netmask, Netmask ) &&
	    AddrIsEqual( &NCE->Address, Router ) &&
	    NCE->Interface == Interface ) {
	    Found = TRUE;
	    break;
	}

	Current = NULL;
        CurrentEntry = NextEntry;
    }

    if( Found ) {
        TI_DbgPrint(DEBUG_ROUTER, ("Deleting route\n"));
        DestroyFIBE( Current );
    }

    RouterDumpRoutes();

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    if (Found)
        RouteChangeNotify4();

    TI_DbgPrint(DEBUG_ROUTER, ("Leaving\n"));

    return Found ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}


PFIB_ENTRY RouterCreateRoute(
    PIP_ADDRESS NetworkAddress,
    PIP_ADDRESS Netmask,
    PIP_ADDRESS RouterAddress,
    PIP_INTERFACE Interface,
    UINT Metric)
/*
 * FUNCTION: Creates a route with IPv4 addresses as parameters
 * ARGUMENTS:
 *     NetworkAddress = Address of network
 *     Netmask        = Netmask of network
 *     RouterAddress  = Address of router to use
 *     Interface      = Network interface
 *     Metric         = Cost of the route, 0: the metric of the interface (automatic by link speed unless set)
 * RETURNS:
 *     Pointer to FIB entry if the route was created, NULL if not.
 *     The FIB entry references the NTE. The caller is responsible
 *     for providing this reference
 */
{
    KIRQL OldIrql;
    PLIST_ENTRY CurrentEntry;
    PLIST_ENTRY NextEntry;
    PFIB_ENTRY Current;
    PNEIGHBOR_CACHE_ENTRY NCE;

    TcpipAcquireSpinLock(&FIBLock, &OldIrql);

    CurrentEntry = FIBListHead.Flink;
    while (CurrentEntry != &FIBListHead) {
        NextEntry = CurrentEntry->Flink;
        Current = CONTAINING_RECORD(CurrentEntry, FIB_ENTRY, ListEntry);

        NCE   = Current->Router;

        if(AddrIsEqual(NetworkAddress, &Current->NetworkAddress) &&
           AddrIsEqual(Netmask, &Current->Netmask) &&
           NCE->Interface == Interface)
        {
            TI_DbgPrint(DEBUG_ROUTER,("Attempting to add duplicate route to %s\n", A2S(NetworkAddress)));
            TcpipReleaseSpinLock(&FIBLock, OldIrql);
            return NULL;
        }

        CurrentEntry = NextEntry;
    }

    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    /* The NCE references RouterAddress. The NCE is referenced for us */
    NCE = NBFindOrCreateNeighbor(Interface, RouterAddress, TRUE);

    if (!NCE) {
        /* Not enough free resources, or the interface went away */
        return NULL;
    }

    /* The FIB entry takes its own reference. The result is only tested by the callers:
       it is not used after the lock is released */
    Current = RouterAddRouteEx(NetworkAddress, Netmask, NCE, Metric, Metric != 0);
    NBDereferenceNeighbor(NCE);

    return Current;
}


NTSTATUS RouterStartup(
    VOID)
/*
 * FUNCTION: Initializes the routing subsystem
 * RETURNS:
 *     Status of operation
 */
{
    TI_DbgPrint(DEBUG_ROUTER, ("Called.\n"));

    /* Initialize the Forward Information Base */
    InitializeListHead(&FIBListHead);
    TcpipInitializeSpinLock(&FIBLock);

    return STATUS_SUCCESS;
}


NTSTATUS RouterShutdown(
    VOID)
/*
 * FUNCTION: Shuts down the routing subsystem
 * RETURNS:
 *     Status of operation
 */
{
    KIRQL OldIrql;

    TI_DbgPrint(DEBUG_ROUTER, ("Called.\n"));

    /* Clear Forward Information Base */
    TcpipAcquireSpinLock(&FIBLock, &OldIrql);
    DestroyFIBEs();
    TcpipReleaseSpinLock(&FIBLock, OldIrql);

    return STATUS_SUCCESS;
}

/* EOF */
