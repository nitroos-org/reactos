/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        network/ip.c
 * PURPOSE:     Internet Protocol module
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 * REVISIONS:
 *   CSH 01/08-2000 Created
 */

#include "precomp.h"

#define __LWIP_INET_H__
#include "lwip/netifapi.h"
#include <nitrofwk.h>
#include <igmp.h>


LIST_ENTRY InterfaceListHead;
KSPIN_LOCK InterfaceListLock;
LIST_ENTRY NetTableListHead;
KSPIN_LOCK NetTableListLock;
BOOLEAN IPInitialized = FALSE;
BOOLEAN IpWorkItemQueued = FALSE;
/* Work around calling timer at Dpc level */

IP_PROTOCOL_HANDLER ProtocolTable[IP_PROTOCOL_TABLE_SIZE];

ULONG IpTimerExpirations;

VOID
TCPRegisterInterface(PIP_INTERFACE IF);

VOID
TCPUnregisterInterface(PIP_INTERFACE IF);

VOID DeinitializePacket(
    PVOID Object)
/*
 * FUNCTION: Frees buffers attached to the packet
 * ARGUMENTS:
 *     Object = Pointer to an IP packet structure
 */
{
    PIP_PACKET IPPacket = Object;

    TI_DbgPrint(MAX_TRACE, ("Freeing object: 0x%p\n", Object));

    /* Detect double free */
    ASSERT(IPPacket->Type != 0xFF);
    IPPacket->Type = 0xFF;

    /* Check if there's a packet to free */
    if (IPPacket->NdisPacket != NULL)
    {
        if (IPPacket->ReturnPacket)
        {
            /* Return the packet to the miniport driver */
            TI_DbgPrint(MAX_TRACE, ("Returning packet 0x%p\n",
                                    IPPacket->NdisPacket));
            NdisReturnPackets(&IPPacket->NdisPacket, 1);
        }
        else
        {
            /* Free it the conventional way */
            TI_DbgPrint(MAX_TRACE, ("Freeing packet 0x%p\n",
                                    IPPacket->NdisPacket));
            FreeNdisPacket(IPPacket->NdisPacket);
        }
    }

    /* Check if we have a pool-allocated header */
    if (!IPPacket->MappedHeader && IPPacket->Header)
    {
        /* Free it */
        TI_DbgPrint(MAX_TRACE, ("Freeing header: 0x%p\n",
                                IPPacket->Header));
        ExFreePoolWithTag(IPPacket->Header,
                          PACKET_BUFFER_TAG);
    }
}

VOID FreeIF(
    PVOID Object)
/*
 * FUNCTION: Frees an interface object
 * ARGUMENTS:
 *     Object = Pointer to an interface structure
 */
{
    ExFreePoolWithTag(Object, IP_INTERFACE_TAG);
}

PIP_PACKET IPInitializePacket(
    PIP_PACKET IPPacket,
    ULONG Type)
/*
 * FUNCTION: Creates an IP packet object
 * ARGUMENTS:
 *     Type = Type of IP packet
 * RETURNS:
 *     Pointer to the created IP packet. NULL if there was not enough free resources.
 */
{
    RtlZeroMemory(IPPacket, sizeof(IP_PACKET));

    IPPacket->Free     = DeinitializePacket;
    IPPacket->Type     = Type;

    return IPPacket;
}


VOID NTAPI IPTimeoutDpcFn(PKDPC Dpc,
                          PVOID DeferredContext,
                          PVOID SystemArgument1,
                          PVOID SystemArgument2)
/*
 * FUNCTION: Timeout DPC
 * ARGUMENTS:
 *     Dpc             = Pointer to our DPC object
 *     DeferredContext = Pointer to context information (unused)
 *     SystemArgument1 = Unused
 *     SystemArgument2 = Unused
 * NOTES:
 *     This routine is dispatched once in a while to do maintenance jobs
 */
{
    IpTimerExpirations++;

    if ((IpTimerExpirations % 10) == 0)
    {
        LogActiveObjects();
    }

    /* Check if datagram fragments have taken too long to assemble */
    IPDatagramReassemblyTimeout();

    /* Clean possible outdated cached neighbor addresses */
    NBTimeout();

    /* A multicast list that could not be applied (queueing failed, the adapter was resetting) */
    LanMulticastTick();

    /* The next address probe or announcement of an interface */
    IPAcdTick();
}


VOID DefaultProtocolHandler(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket);

VOID IPDispatchProtocol(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket)
/*
 * FUNCTION: IP protocol dispatcher
 * ARGUMENTS:
 *     NTE      = Pointer to net table entry which the packet was received on
 *     IPPacket = Pointer to an IP packet that was received
 * NOTES:
 *     This routine examines the IP header and passes the packet on to the
 *     right upper level protocol receive handler
 */
{
    UINT Protocol;
    IP_ADDRESS SrcAddress;

    switch (IPPacket->Type) {
    case IP_ADDRESS_V4:
        Protocol = ((PIPv4_HEADER)(IPPacket->Header))->Protocol;
        AddrInitIPv4(&SrcAddress, ((PIPv4_HEADER)(IPPacket->Header))->SrcAddr);
        break;
    case IP_ADDRESS_V6:
        /* FIXME: IPv6 addresses not supported */
        TI_DbgPrint(MIN_TRACE, ("IPv6 datagram discarded.\n"));
        return;
    default:
        TI_DbgPrint(MIN_TRACE, ("Unrecognized datagram discarded.\n"));
        return;
    }

    /* NitroOS inbound filter: the one place every complete received datagram passes */
    if (!NITROFW_INBOUND_OK(Interface, IPPacket, Protocol))
    {
        IP4_COUNT(InDiscards);
        return;
    }

    NBResetNeighborTimeout(&SrcAddress);

    if (Protocol < IP_PROTOCOL_TABLE_SIZE)
    {
       /* A protocol nobody registered is counted by the default handler */
       if (ProtocolTable[Protocol] != DefaultProtocolHandler)
           IP4_COUNT(InDelivers);

       /* Call the appropriate protocol handler */
       (*ProtocolTable[Protocol])(Interface, IPPacket);
    }
    else
    {
       IP4_COUNT(InUnknownProtos);
    }
}


PIP_INTERFACE IPCreateInterface(
    PLLIP_BIND_INFO BindInfo)
/*
 * FUNCTION: Creates an IP interface
 * ARGUMENTS:
 *     BindInfo = Pointer to link layer to IP binding information
 * RETURNS:
 *     Pointer to IP_INTERFACE structure, NULL if there was
 *     not enough free resources
 */
{
    PIP_INTERFACE IF;

    TI_DbgPrint(DEBUG_IP, ("Called. BindInfo (0x%X).\n", BindInfo));

#if DBG
    if (BindInfo->Address) {
        PUCHAR A = BindInfo->Address;
        TI_DbgPrint(DEBUG_IP, ("Interface address (%02X %02X %02X %02X %02X %02X).\n",
            A[0], A[1], A[2], A[3], A[4], A[5]));
    }
#endif

    IF = ExAllocatePoolWithTag(NonPagedPool, sizeof(IP_INTERFACE),
                               IP_INTERFACE_TAG);
    if (!IF) {
        TI_DbgPrint(MIN_TRACE, ("Insufficient resources.\n"));
        return NULL;
    }

	RtlZeroMemory(IF, sizeof(IP_INTERFACE));

    /* IPUnregisterInterface may run for an interface that was never registered */
    InitializeListHead(&IF->ListEntry);

    IF->Free       = FreeIF;
    IF->RefCount   = 1;
    IF->Release    = BindInfo->Release;
    IF->Context    = BindInfo->Context;
    IF->HeaderSize = BindInfo->HeaderSize;
    IF->MinFrameSize = BindInfo->MinFrameSize;
    IF->Address       = BindInfo->Address;
    IF->AddressLength = BindInfo->AddressLength;
    IF->Transmit      = BindInfo->Transmit;
    IF->SetMulticast  = BindInfo->SetMulticast;

	IF->Unicast.Type = IP_ADDRESS_V4;
	IF->PointToPoint.Type = IP_ADDRESS_V4;
	IF->Netmask.Type = IP_ADDRESS_V4;
	IF->Broadcast.Type = IP_ADDRESS_V4;

    TcpipInitializeSpinLock(&IF->Lock);
    TcpipInitializeSpinLock(&IF->NteLock);

    IF->TCPContext = ExAllocatePool
	( NonPagedPool, sizeof(struct netif));
    if (!IF->TCPContext) {
        ExFreePoolWithTag(IF, IP_INTERFACE_TAG);
        return NULL;
    }

    TCPRegisterInterface(IF);

    /* An adapter without its TDI entities would be missing from the
       interface tables for good: fail the creation instead */
    if (!NT_SUCCESS(InsertTDIInterfaceEntity( IF ))) {
        TCPUnregisterInterface(IF);
        ExFreePool(IF->TCPContext);
        ExFreePoolWithTag(IF, IP_INTERFACE_TAG);
        return NULL;
    }

    return IF;
}


VOID IPReferenceInterface(
    PIP_INTERFACE IF)
{
    LONG RefCount = InterlockedIncrement(&IF->RefCount);

    ASSERT(RefCount > 1);
    UNREFERENCED_PARAMETER(RefCount);
}

VOID IPDereferenceInterface(
    PIP_INTERFACE IF)
/*
 * FUNCTION: Drops a reference to an interface, and frees it with the last one
 * NOTES:
 *     At <= DISPATCH_LEVEL, also under the neighbor cache and FIB locks: the interface is
 *     off every list and its TCP and TDI parts are gone (IPDestroyInterface) by then
 */
{
    LONG RefCount = InterlockedDecrement(&IF->RefCount);

    ASSERT(RefCount >= 0);
    if (RefCount != 0)
        return;

    TI_DbgPrint(DEBUG_IP, ("Freeing IF (0x%X).\n", IF));

    if (IF->Release)
        IF->Release(IF->Context);

    ExFreePool(IF->TCPContext);
    IF->Free(IF);
}

VOID IPDestroyInterface(
    PIP_INTERFACE IF)
/*
 * FUNCTION: Destroys an IP interface
 * ARGUMENTS:
 *     IF = Pointer to interface to destroy
 * NOTES:
 *     At PASSIVE_LEVEL, after IPUnregisterInterface and the removal of its routes and
 *     neighbors, or before IPRegisterInterface. Drops the reference of the link layer:
 *     the memory goes when the last neighbor or caller still using it lets go
 */
{
    TI_DbgPrint(DEBUG_IP, ("Called. IF (0x%X).\n", IF));

    RemoveTDIInterfaceEntity( IF );

    TCPUnregisterInterface(IF);

    IPDereferenceInterface(IF);
}

VOID IPAddInterfaceRoute( PIP_INTERFACE IF ) {
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_ADDRESS NetworkAddress;

    /* Add a permanent neighbor for this NTE */
    NCE = NBAddNeighbor(IF, &IF->Unicast,
			IF->Address, IF->AddressLength,
			NUD_PERMANENT, 0);
    if (!NCE) {
	TI_DbgPrint(MIN_TRACE, ("Could not create NCE.\n"));
        return;
    }

    AddrWidenAddress( &NetworkAddress, &IF->Unicast, &IF->Netmask );

    if (!RouterAddRoute(&NetworkAddress, &IF->Netmask, NCE, ROUTER_ONLINK_METRIC)) {
	TI_DbgPrint(MIN_TRACE, ("Could not add route due to insufficient resources.\n"));
    }

    NBDereferenceNeighbor(NCE);

    /* Check that nobody else on the link has the address, then announce it to update the neighbor caches of
     * other computers: a bare gratuitous ARP on a foreign network would poison the entry of the real owner */
    if (IF != Loopback)
       IPAcdStart(IF);

    TCPUpdateInterfaceIPInformation(IF);
}

/* Starts the address probes and the announcement of the IPv4 address of an interface (RFC 5227; Windows does so
 * after every link up and when an address is added). The steps are sent by IPAcdTick, one a second. A reply to a
 * probe is not acted on yet: what Windows does on a conflict is not recorded. */
VOID IPAcdStart(PIP_INTERFACE IF)
{
    IPv4_RAW_ADDRESS Address;

    if (!IF || IF == Loopback || IF->Unicast.Type != IP_ADDRESS_V4)
        return;

    Address = IF->Unicast.Address.IPv4Address;
    if (Address == 0 || (((PUCHAR)&Address)[0] == 127))
        return;

    IF->AcdAddress = Address;
    InterlockedExchange(&IF->AcdSteps, ACD_PROBES + 1);
}

/* Once a second (IPTimeoutDpcFn, DISPATCH_LEVEL): the next probe, or the announcement after the last one. The
 * interface list lock keeps the interfaces alive; ARP requests are sent with the neighbor table locks held as well */
VOID IPAcdTick(VOID)
{
    PLIST_ENTRY Entry;
    PIP_INTERFACE IF;
    KIRQL OldIrql;
    LONG Steps;

    TcpipAcquireSpinLock(&InterfaceListLock, &OldIrql);
    for (Entry = InterfaceListHead.Flink; Entry != &InterfaceListHead; Entry = Entry->Flink)
    {
        IF = CONTAINING_RECORD(Entry, IP_INTERFACE, ListEntry);

        Steps = IF->AcdSteps;
        if (Steps <= 0)
            continue;

        /* The address went away or changed: its own start (if any) has set a new sequence */
        if (IF->Unbound || IF->Unicast.Type != IP_ADDRESS_V4 || IF->Unicast.Address.IPv4Address != IF->AcdAddress)
        {
            InterlockedExchange(&IF->AcdSteps, 0);
            continue;
        }

        if (Steps > 1)
        {
            ARPTransmitProbe(IF, IF->AcdAddress);
        }
        else
        {
            IPv4_RAW_ADDRESS Others[IP_MAX_NTE];
            UINT Count, i;
            KIRQL OldIrql2;

            ARPTransmitGratuitous(IF, IF->AcdAddress);

            /* the additional addresses of the interface are announced after the probes of the first one passed */
            TcpipAcquireSpinLock(&IF->NteLock, &OldIrql2);
            Count = min(IF->NteCount, IP_MAX_NTE);
            for (i = 0; i < Count; i++)
                Others[i] = IF->Nte[i].Address;
            TcpipReleaseSpinLock(&IF->NteLock, OldIrql2);
            for (i = 0; i < Count; i++)
                ARPTransmitGratuitous(IF, Others[i]);
        }
        InterlockedDecrement(&IF->AcdSteps);
    }
    TcpipReleaseSpinLock(&InterfaceListLock, OldIrql);
}

/* The neighbor entry (the stack answers for the address: ARP, the local sender) and the on-link route of an additional
 * address of the interface. An address added while the interface runs is announced at once; the addresses read when the
 * adapter starts are not (Announce FALSE): the announcement of the first address, which follows its probes, announces
 * the additional addresses with it (IPAcdTick) */
VOID IPAddNteRoute(PIP_INTERFACE IF, IPv4_RAW_ADDRESS Address, IPv4_RAW_ADDRESS Netmask, BOOLEAN Announce)
{
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_ADDRESS Unicast, Mask, NetworkAddress;

    AddrInitIPv4(&Unicast, Address);
    AddrInitIPv4(&Mask, Netmask);

    NCE = NBAddNeighbor(IF, &Unicast, IF->Address, IF->AddressLength, NUD_PERMANENT, 0);
    if (!NCE) {
        TI_DbgPrint(MIN_TRACE, ("Could not create NCE.\n"));
        return;
    }

    AddrWidenAddress(&NetworkAddress, &Unicast, &Mask);

    if (!RouterAddRoute(&NetworkAddress, &Mask, NCE, ROUTER_ONLINK_METRIC)) {
        TI_DbgPrint(MIN_TRACE, ("Could not add route due to insufficient resources.\n"));
    }

    NBDereferenceNeighbor(NCE);

    /* Tell the other hosts of the link that the address is here */
    if (Announce && IF != Loopback)
        ARPTransmitGratuitous(IF, Address);
}

VOID IPRemoveNteRoute(PIP_INTERFACE IF, IPv4_RAW_ADDRESS Address, IPv4_RAW_ADDRESS Netmask)
{
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_ADDRESS Unicast, Mask, GeneralRoute;

    AddrInitIPv4(&Unicast, Address);
    AddrInitIPv4(&Mask, Netmask);

    NCE = NBLocateNeighbor(&Unicast, IF);
    if (NCE)
    {
        AddrWidenAddress(&GeneralRoute, &Unicast, &Mask);
        RouterRemoveRoute(&GeneralRoute, &Mask, &Unicast, IF);

        NBRemoveNeighbor(NCE);
        NBDereferenceNeighbor(NCE);
    }
}

BOOLEAN IPRegisterInterface(
    PIP_INTERFACE IF)
/*
 * FUNCTION: Registers an IP interface with IP layer
 * ARGUMENTS:
 *     IF = Pointer to interface to register
 * RETURNS;
 *     TRUE if interface was successfully registered, FALSE if not
 */
{
    KIRQL OldIrql;
    /* Windows numbers its interfaces from 1: the loopback interface registered first is index 1.
       Index 0 means "no interface" to the callers (GetIfEntry2, IP_PKTINFO, the NTE contexts) */
    UINT ChosenIndex = 1;
    BOOLEAN IndexHasBeenChosen;
    IF_LIST_ITER(Interface);

    TI_DbgPrint(MID_TRACE, ("Called. IF (0x%X).\n", IF));

    TcpipAcquireSpinLock(&IF->Lock, &OldIrql);

    /* Choose an index */
    do {
        IndexHasBeenChosen = TRUE;
        ForEachInterface(Interface) {
            if( Interface->Index == ChosenIndex ) {
                ChosenIndex++;
                IndexHasBeenChosen = FALSE;
            }
        } EndFor(Interface);
    } while( !IndexHasBeenChosen );

    IF->Index = ChosenIndex;

    /* Add interface to the global interface list */
    TcpipInterlockedInsertTailList(&InterfaceListHead,
				   &IF->ListEntry,
				   &InterfaceListLock);

    TcpipReleaseSpinLock(&IF->Lock, OldIrql);

    AddrChangeNotifyAll();

    return TRUE;
}

VOID IPRemoveInterfaceRoute( PIP_INTERFACE IF ) {
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_ADDRESS GeneralRoute;

    NCE = NBLocateNeighbor(&IF->Unicast, IF);
    if (NCE)
    {
       TI_DbgPrint(DEBUG_IP,("Removing interface Addr %s\n", A2S(&IF->Unicast)));
       TI_DbgPrint(DEBUG_IP,("                   Mask %s\n", A2S(&IF->Netmask)));

       AddrWidenAddress(&GeneralRoute,&IF->Unicast,&IF->Netmask);

       RouterRemoveRoute(&GeneralRoute, &IF->Netmask, &IF->Unicast, IF);

       NBRemoveNeighbor(NCE);
       NBDereferenceNeighbor(NCE);
    }
}

VOID IPUnregisterInterface(
    PIP_INTERFACE IF)
/*
 * FUNCTION: Unregisters an IP interface with IP layer
 * ARGUMENTS:
 *     IF = Pointer to interface to unregister
 */
{
    KIRQL OldIrql3;

    TI_DbgPrint(DEBUG_IP, ("Called. IF (0x%X).\n", IF));

    /* No neighbor or route is added to it from now on: NBAddNeighbor and RouterAddRoute check
       this under the locks that NBDestroyNeighborsForInterface and RouterRemoveRoutesForInterface
       take afterwards, so these find whatever was added meanwhile */
    InterlockedExchange(&IF->Unbound, TRUE);

    /* nothing more is reported there */
    IGMPInterfaceGone(IF->Index);

    IPRemoveInterfaceRoute( IF );

    /* Self-linked if it was never registered (a failed bind) */
    TcpipAcquireSpinLock(&InterfaceListLock, &OldIrql3);
    if (!IsListEmpty(&IF->ListEntry)) {
        RemoveEntryList(&IF->ListEntry);
        InitializeListHead(&IF->ListEntry);
    }
    TcpipReleaseSpinLock(&InterfaceListLock, OldIrql3);

    AddrChangeNotifyAll();
}


VOID DefaultProtocolHandler(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket)
/*
 * FUNCTION: Default handler for Internet protocols
 * ARGUMENTS:
 *     NTE      = Pointer to net table entry which the packet was received on
 *     IPPacket = Pointer to an IP packet that was received
 */
{
    TI_DbgPrint(MID_TRACE, ("[IF %x] Packet of unknown Internet protocol "
			    "discarded.\n", Interface));

    Interface->Stats.InDiscardedUnknownProto++;
    IP4_COUNT(InUnknownProtos);
}


VOID IPRegisterProtocol(
    UINT ProtocolNumber,
    IP_PROTOCOL_HANDLER Handler)
/*
 * FUNCTION: Registers a handler for an IP protocol number
 * ARGUMENTS:
 *     ProtocolNumber = Internet Protocol number for which to register handler
 *     Handler        = Pointer to handler to be called when a packet is received
 * NOTES:
 *     To unregister a protocol handler, call this function with Handler = NULL
 */
{
    if (ProtocolNumber >= IP_PROTOCOL_TABLE_SIZE) {
        TI_DbgPrint(MIN_TRACE, ("Protocol number is out of range (%d).\n", ProtocolNumber));
        return;
    }

    ProtocolTable[ProtocolNumber] = Handler ? Handler : DefaultProtocolHandler;
}


NTSTATUS IPStartup(PUNICODE_STRING RegistryPath)
/*
 * FUNCTION: Initializes the IP subsystem
 * ARGUMENTS:
 *     RegistryPath = Our registry node for configuration parameters
 * RETURNS:
 *     Status of operation
 */
{
    UINT i;

    TI_DbgPrint(MAX_TRACE, ("Called.\n"));

    /* Initialize lookaside lists */
    ExInitializeNPagedLookasideList(
      &IPDRList,                      /* Lookaside list */
	    NULL,                           /* Allocate routine */
	    NULL,                           /* Free routine */
	    0,                              /* Flags */
	    sizeof(IPDATAGRAM_REASSEMBLY),  /* Size of each entry */
	    DATAGRAM_REASSEMBLY_TAG,        /* Tag */
	    0);                             /* Depth */

    ExInitializeNPagedLookasideList(
      &IPFragmentList,                /* Lookaside list */
	    NULL,                           /* Allocate routine */
	    NULL,                           /* Free routine */
	    0,                              /* Flags */
	    sizeof(IP_FRAGMENT),            /* Size of each entry */
	    DATAGRAM_FRAGMENT_TAG,          /* Tag */
	    0);                             /* Depth */

    ExInitializeNPagedLookasideList(
      &IPHoleList,                    /* Lookaside list */
	    NULL,                           /* Allocate routine */
	    NULL,                           /* Free routine */
	    0,                              /* Flags */
	    sizeof(IPDATAGRAM_HOLE),        /* Size of each entry */
	    DATAGRAM_HOLE_TAG,              /* Tag */
	    0);                             /* Depth */

    /* Start routing subsystem */
    RouterStartup();

    /* Start neighbor cache subsystem */
    NBStartup();

    /* Fill the protocol dispatch table with pointers
       to the default protocol handler */
    for (i = 0; i < IP_PROTOCOL_TABLE_SIZE; i++)
        IPRegisterProtocol(i, DefaultProtocolHandler);

    /* Initialize NTE list and protecting lock */
    InitializeListHead(&NetTableListHead);
    TcpipInitializeSpinLock(&NetTableListLock);

    /* Initialize reassembly list and protecting lock */
    InitializeListHead(&ReassemblyListHead);
    TcpipInitializeSpinLock(&ReassemblyListLock);

    IPInitialized = TRUE;

    return STATUS_SUCCESS;
}


NTSTATUS IPShutdown(
    VOID)
/*
 * FUNCTION: Shuts down the IP subsystem
 * RETURNS:
 *     Status of operation
 */
{
    TI_DbgPrint(MAX_TRACE, ("Called.\n"));

    if (!IPInitialized)
        return STATUS_SUCCESS;

    /* Shutdown neighbor cache subsystem */
    NBShutdown();

    /* Shutdown routing subsystem */
    RouterShutdown();

    IPFreeReassemblyList();

    /* Destroy lookaside lists */
    ExDeleteNPagedLookasideList(&IPHoleList);
    ExDeleteNPagedLookasideList(&IPDRList);
    ExDeleteNPagedLookasideList(&IPFragmentList);

    IPInitialized = FALSE;

    return STATUS_SUCCESS;
}

/* EOF */
