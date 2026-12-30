
#include "precomp.h"

#include "lwip/pbuf.h"
#include "lwip/netifapi.h"
#include "lwip/ip.h"
#include "lwip/api.h"
#include "lwip/tcpip.h"
#include "lwip/nd6.h"
#include <ipifcons.h>

/* TCP segments that may wait for an unresolved neighbour: on one, and in all */
#define TCP_UNRESOLVED_PER_NEIGHBOR 16
#define TCP_UNRESOLVED_TOTAL        256

static LONG TCPUnresolvedSegments;

/* if6.c */
err_t
TCPSendData6Callback(struct netif *netif, struct pbuf *p, const ip6_addr_t *Dest);

/* Context is non-NULL for a segment counted in TCPUnresolvedSegments */
static
VOID
TCPSendDataComplete(PVOID Context, PNDIS_PACKET NdisPacket, NDIS_STATUS NdisStatus)
{
    if (Context)
        InterlockedDecrement(&TCPUnresolvedSegments);

    FreeNdisPacket(NdisPacket);
}

err_t
TCPSendDataCallback(struct netif *netif, struct pbuf *p, const ip4_addr_t *dest)
{
    NDIS_STATUS NdisStatus;
    PNEIGHBOR_CACHE_ENTRY NCE;
    IP_PACKET Packet;
    IP_ADDRESS RemoteAddress, LocalAddress;
    PIPv4_HEADER Header;
    ULONG Length;
    ULONG TotalLength;
    BOOLEAN Unresolved;

    /* The caller frees the pbuf struct */

    if (((*(u8_t*)p->payload) & 0xF0) == 0x40)
    {
        Header = p->payload;

        LocalAddress.Type = IP_ADDRESS_V4;
        LocalAddress.Address.IPv4Address = Header->SrcAddr;

        RemoteAddress.Type = IP_ADDRESS_V4;
        RemoteAddress.Address.IPv4Address = Header->DstAddr;
    }
    else
    {
        return ERR_IF;
    }

    /* A whole TCP datagram to the loopback netif goes straight to the loopback queue (loopback.c).
     * Fragments take the IP layer's path, which reassembles them */
    if (LoopFastPath && netif->state == Loopback && Header->Protocol == IPPROTO_TCP &&
        p->len >= sizeof(IPv4_HEADER) && p->tot_len <= netif->mtu &&
        !(WN2H(Header->FlagsFragOfs) & (IPv4_MF_MASK | IPv4_FRAGOFS_MASK)))
    {
        return LoopTransmitPbuf(p) ? ERR_OK : ERR_MEM;
    }

    IPInitializePacket(&Packet, LocalAddress.Type);

    if (!(NCE = RouteGetRouteToDestination(&RemoteAddress)))
    {
        return ERR_RTE;
    }

    NdisStatus = AllocatePacketWithBuffer(&Packet.NdisPacket, NULL, p->tot_len);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
    {
        NBDereferenceNeighbor(NCE);
        return ERR_MEM;
    }

    GetDataPtr(Packet.NdisPacket, 0, (PCHAR*)&Packet.Header, &Packet.TotalSize);
    Packet.MappedHeader = TRUE;

    ASSERT(Packet.TotalSize == p->tot_len);

    TotalLength = p->tot_len;
    Length = 0;
    while (Length < TotalLength)
    {
        /* The packet has room for TotalLength bytes: a chain that holds another number of bytes is not sent */
        if (!p || p->len > TotalLength - Length)
        {
            ASSERT(FALSE);
            FreeNdisPacket(Packet.NdisPacket);
            NBDereferenceNeighbor(NCE);
            return ERR_BUF;
        }
        ASSERT(p->tot_len == TotalLength - Length);
        RtlCopyMemory((PCHAR)Packet.Header + Length, p->payload, p->len);
        Length += p->len;
        p = p->next;
    }
    ASSERT(Length == TotalLength);

    Packet.HeaderSize = sizeof(IPv4_HEADER);
    Packet.TotalSize = TotalLength;
    Packet.SrcAddr = LocalAddress;
    Packet.DstAddr = RemoteAddress;

    /* lwIP's output runs under the core lock, and IPSendDatagram waits until the packet has
     * left, which includes resolving the neighbour's address: a neighbour that does not answer
     * held the lock for seconds. lwIP builds a complete datagram and fragments it to its
     * interface's MTU, so queue it on the neighbour as it is and free it when it has left.
     * Segments to unresolved neighbours (such as resets to spoofed sources) are limited, so
     * they cannot take the packet pool from other traffic */
    if (TotalLength <= NCE->Interface->MTU)
    {
        Unresolved = (NCE->State & NUD_INCOMPLETE) != 0;

        if (Unresolved && InterlockedIncrement(&TCPUnresolvedSegments) > TCP_UNRESOLVED_TOTAL)
        {
            InterlockedDecrement(&TCPUnresolvedSegments);
            FreeNdisPacket(Packet.NdisPacket);
            NBDereferenceNeighbor(NCE);
            return ERR_MEM;
        }

        /* The packet waits on the NCE without a reference of its own: the NCE completes
           whatever is queued on it when it leaves the cache, or with its last reference */
        if (!NBQueuePacketLimited(NCE, Packet.NdisPacket, TCPSendDataComplete,
                                  Unresolved ? &TCPUnresolvedSegments : NULL,
                                  TCP_UNRESOLVED_PER_NEIGHBOR))
        {
            if (Unresolved)
                InterlockedDecrement(&TCPUnresolvedSegments);
            FreeNdisPacket(Packet.NdisPacket);
            NBDereferenceNeighbor(NCE);
            return ERR_MEM;
        }

        NBDereferenceNeighbor(NCE);
        return ERR_OK;
    }

    /* IPSendDatagram fragments it and waits for each fragment, which for an unresolved
     * neighbour means waiting for resolution under the core lock: let lwIP try again later */
    if (NCE->State & NUD_INCOMPLETE)
    {
        FreeNdisPacket(Packet.NdisPacket);
        NBDereferenceNeighbor(NCE);
        return ERR_MEM;
    }

    NdisStatus = IPSendDatagram(&Packet, NCE);
    NBDereferenceNeighbor(NCE);
    if (!NT_SUCCESS(NdisStatus))
        return ERR_RTE;

    return 0;
}

/* lwIP's interface list and the state of its interfaces belong to lwIP: they change under the core lock, as
 * lwIP's own timers (nd6_tmr walks every interface) and the routing of each datagram read them under it. The
 * *Locked functions are called with the lock held, which TCPInterfaceInit is (inside netif_add) */
static
VOID
TCPUpdateInterfaceStateLocked(PIP_INTERFACE IF, BOOLEAN HasIPv4Address)
{
    struct netif *netif = IF->TCPContext;

    if (HasIPv4Address)
    {
        netif_set_up(netif);
        netif_set_default(netif);
    }
    else if (TCPIpv6Links && (netif_is_link_up(netif) || netif_is_up(netif)))
    {
        /* IPv6 needs no IPv4 address: its link-local address is formed, checked (DAD) and used with the
         * link alone, and lwIP does all of that only on an interface that is up. An interface that is up stays up
         * when its link drops: bringing it down would clear its IPv6 prefixes, routers and routes, which Windows
         * keeps over a media disconnect (the addresses are checked again when the link comes back) */
        netif_set_up(netif);
    }
    else
    {
        netif_set_down(netif);
    }
}

static
VOID
TCPUpdateInterfaceLinkStatusLocked(PIP_INTERFACE IF)
{
    ULONG OperationalStatus;

    GetInterfaceConnectionStatus(IF, &OperationalStatus);

    if (OperationalStatus == MIB_IF_OPER_STATUS_OPERATIONAL)
        netif_set_link_up(IF->TCPContext);
    else
        netif_set_link_down(IF->TCPContext);

    /* Without IPv6 the interface is up exactly when it has an IPv4 address, whatever its link does. With it,
     * an interface without an IPv4 address follows its link */
    if (TCPIpv6Links && ip4_addr_isany_val(*netif_ip4_addr((struct netif *)IF->TCPContext)))
        TCPUpdateInterfaceStateLocked(IF, FALSE);
}

static
VOID
TCPUpdateInterfaceIPInformationLocked(PIP_INTERFACE IF)
{
    struct netif *netif = IF->TCPContext;
    ip4_addr_t ipaddr;
    ip4_addr_t netmask;
    ip4_addr_t gw;
    u16_t OldMtu, LinkMtu, OldMtu6;

    gw.addr = 0;

    /* The netif is created before the interface knows its MTU; lwIP limits its segments and
     * fragments its datagrams to this value, and skips both while it is 0 */
    OldMtu = netif->mtu;
    netif->mtu = (u16_t)min(IF->MTU, 0xFFFF);
    /* IPv6 starts from the same MTU and never exceeds it; a lower one a router advertisement set stays
     * (this runs again on every reconfiguration and IPv4 address change). An mtu6 that equals the link MTU
     * from before was not lowered, so it follows a link MTU that grows. (An advertisement of exactly the old
     * link MTU cannot be told apart from that; the next advertisement sets it again.) */
    /* IPv4 and IPv6 each have an MTU that can be set by hand below the link MTU (ifcfg.c); IPv6 starts from the
     * link MTU, not from the IPv4 one */
    OldMtu6 = netif->mtu6;
    LinkMtu = (u16_t)min(IF->LinkMtu ? IF->LinkMtu : IF->MTU, 0xFFFF);
    if (IF->Ip6MtuConfig)
        netif->mtu6 = (u16_t)min(IF->Ip6MtuConfig, LinkMtu);
    else if (netif->mtu6 == 0 || netif->mtu6 > LinkMtu || netif->mtu6 == OldMtu)
        netif->mtu6 = LinkMtu;
    /* the path MTUs lwIP keeps for destinations started from the old MTU: they start again from the new one */
    if (netif->mtu6 != OldMtu6)
        nd6_clear_destination_cache();

    GetInterfaceIPv4Address(IF,
                            ADE_UNICAST,
                            (PULONG)&ipaddr.addr);

    GetInterfaceIPv4Address(IF,
                            ADE_ADDRMASK,
                            (PULONG)&netmask.addr);

    netif_set_addr(netif, &ipaddr, &netmask, &gw);

    TCPUpdateInterfaceStateLocked(IF, ipaddr.addr != 0);
}

VOID
TCPUpdateInterfaceLinkStatus(PIP_INTERFACE IF)
{
    LOCK_TCPIP_CORE();
    TCPUpdateInterfaceLinkStatusLocked(IF);
    UNLOCK_TCPIP_CORE();
}

err_t
TCPInterfaceInit(struct netif *netif)
{
    PIP_INTERFACE IF = netif->state;

    netif->hwaddr_len = IF->AddressLength;
    RtlCopyMemory(netif->hwaddr, IF->Address, netif->hwaddr_len);

    netif->output = TCPSendDataCallback;
    netif->output_ip6 = TCPSendData6Callback;
    netif->mtu = IF->MTU;

    netif->name[0] = 'e';
    netif->name[1] = 'n';

    netif->flags |= NETIF_FLAG_BROADCAST;

    TCPUpdateInterfaceLinkStatusLocked(IF);

    TCPUpdateInterfaceIPInformationLocked(IF);

    TCPInterfaceInit6(IF);

    return 0;
}

/* Called by lwIP's IPv4 input (NitroOS change in ip4_input_accept): is the address one of the additional addresses
 * (AddIPAddress beside the primary one) of the interface of the netif? */
int
NitroNetifHasAdditionalAddress(struct netif *netif, u32_t addr)
{
    if (netif->output != TCPSendDataCallback || netif->state == NULL)
        return 0;

    return IFIsNteIPv4Address((PIP_INTERFACE)netif->state, addr);
}

VOID
TCPRegisterInterface(PIP_INTERFACE IF)
{
    ip4_addr_t ipaddr;
    ip4_addr_t netmask;
    ip4_addr_t gw;

    gw.addr = 0;
    ipaddr.addr = 0;
    netmask.addr = 0;

    LOCK_TCPIP_CORE();
    IF->TCPContext = netif_add(IF->TCPContext,
                               &ipaddr,
                               &netmask,
                               &gw,
                               IF,
                               TCPInterfaceInit,
                               tcpip_input);
    UNLOCK_TCPIP_CORE();
}

VOID
TCPUnregisterInterface(PIP_INTERFACE IF)
{
    LOCK_TCPIP_CORE();
    /* the configured IPv6 routes over it go first (route6.c) */
    TCP6RemoveRoutesOfNetif(IF->TCPContext);
    netif_remove(IF->TCPContext);
    UNLOCK_TCPIP_CORE();
}

VOID
TCPUpdateInterfaceIPInformation(PIP_INTERFACE IF)
{
    LOCK_TCPIP_CORE();
    TCPUpdateInterfaceIPInformationLocked(IF);
    UNLOCK_TCPIP_CORE();
}
