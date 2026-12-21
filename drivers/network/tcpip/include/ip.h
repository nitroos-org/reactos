/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        include/ip.h
 * PURPOSE:     Internet Protocol related definitions
 */

#pragma once

typedef VOID (*OBJECT_FREE_ROUTINE)(PVOID Object);

#define FOURCC(a,b,c,d) (((a)<<24)|((b)<<16)|((c)<<8)|(d))

/* Raw IPv4 style address */
typedef ULONG IPv4_RAW_ADDRESS;
typedef IPv4_RAW_ADDRESS *PIPv4_RAW_ADDRESS;

/* Raw IPv6 style address */
typedef USHORT IPv6_RAW_ADDRESS[8];
typedef IPv6_RAW_ADDRESS *PIPv6_RAW_ADDRESS;

/* IP style address */
typedef struct IP_ADDRESS {
    UCHAR Type;                      /* Type of IP address */
    union {
        IPv4_RAW_ADDRESS IPv4Address;/* IPv4 address (in network byte order) */
        IPv6_RAW_ADDRESS IPv6Address;/* IPv6 address (in network byte order) */
    } Address;
} IP_ADDRESS, *PIP_ADDRESS;

/* IP type constants */
#define IP_ADDRESS_V4   0x04 /* IPv4 style address */
#define IP_ADDRESS_V6   0x06 /* IPv6 style address */


/* IPv4 header format */
typedef struct IPv4_HEADER {
    UCHAR VerIHL;                /* 4-bit version, 4-bit Internet Header Length */
    UCHAR Tos;                   /* Type of Service */
    USHORT TotalLength;          /* Total Length */
    USHORT Id;                   /* Identification */
    USHORT FlagsFragOfs;         /* 3-bit Flags, 13-bit Fragment Offset */
    UCHAR Ttl;                   /* Time to Live */
    UCHAR Protocol;              /* Protocol */
    USHORT Checksum;             /* Header Checksum */
    IPv4_RAW_ADDRESS SrcAddr;    /* Source Address */
    IPv4_RAW_ADDRESS DstAddr;    /* Destination Address */
} IPv4_HEADER, *PIPv4_HEADER;

/* IPv6 header format */
typedef struct IPv6_HEADER {
    ULONG VTF;                   /* Version, Traffic Class, Flow Label */
    USHORT PayloadLength;
    UCHAR NextHeader;            /* Same as Protocol in IPv4 */
    UCHAR HopLimit;              /* Same as Ttl in IPv4 */
    IPv6_RAW_ADDRESS SrcAddr;
    IPv6_RAW_ADDRESS DstAddr;
} IPv6_HEADER, *PIPv6_HEADER;

typedef union _IP_HEADER {
    IPv4_HEADER v4;
    IPv6_HEADER v6;
} IP_HEADER, *PIP_HEADER;

#define IPv4_FRAGOFS_MASK       0x1FFF /* Fragment offset mask (host byte order) */
#define IPv4_MF_MASK            0x2000 /* More fragments (host byte order) */
#define IPv4_DF_MASK            0x4000 /* Don't fragment (host byte order) */
#define IPv4_MAX_HEADER_SIZE    60

/* Packet completion handler prototype */
typedef VOID (*PACKET_COMPLETION_ROUTINE)(
    PVOID Context,
    PNDIS_PACKET NdisPacket,
    NDIS_STATUS NdisStatus);

/* Structure for an IP packet */
typedef struct _IP_PACKET {
    OBJECT_FREE_ROUTINE Free;           /* Routine used to free resources for the object */
    UCHAR Type;                         /* Type of IP packet (see IP_ADDRESS_xx above) */
    UCHAR Flags;                        /* Flags for packet (see IP_PACKET_FLAG_xx below)*/
    BOOLEAN MappedHeader;               /* States whether Header is from an MDL or allocated from pool */
    BOOLEAN ReturnPacket;               /* States whether NdisPacket should be passed to NdisReturnPackets */
    PVOID Header;                       /* Pointer to IP header for this packet */
    UINT HeaderSize;                    /* Size of IP header */
    PVOID Data;                         /* Current pointer into packet data */
    UINT TotalSize;                     /* Total amount of data in packet (IP header and data) */
    UINT Position;                      /* Current logical offset into packet */
    PNDIS_PACKET NdisPacket;            /* Pointer to NDIS packet */
    IP_ADDRESS SrcAddr;                 /* Source address */
    IP_ADDRESS DstAddr;                 /* Destination address */
    BOOLEAN FromOwnLink;                /* The frame is one our own send path looped back (tagged inside NdisSend), not one from the wire */
} IP_PACKET, *PIP_PACKET;

#define IP_PACKET_FLAG_RAW      0x01    /* Raw IP packet */


/* Packet context */
typedef struct _PACKET_CONTEXT {
    PACKET_COMPLETION_ROUTINE DLComplete; /* Data link level completion handler
					   * Also used to link to next packet
					   * in a queue */
    PVOID Context;                        /* Context information for handler */
    UINT  PacketType;                     /* Type of packet */
    BOOLEAN FromOwnLink;                  /* The frame is one our own send path looped back (see LanLoopTagged) */
} PACKET_CONTEXT, *PPACKET_CONTEXT;

/* The ProtocolReserved field is structured as a PACKET_CONTEXT */
#define PC(Packet) ((PPACKET_CONTEXT)(&Packet->ProtocolReserved))

/* Values for address type -- also the interface flags */
/* These values are mean to overlap meaningfully with the BSD ones */
#define ADE_UNICAST     0x01
#define ADE_BROADCAST   0x02
#define ADE_ADDRMASK    0x04
#define ADE_POINTOPOINT 0x10
#define ADE_MULTICAST   0x8000

/* There is one NTE for each source (unicast) address assigned to an interface */
/* Link layer transmit prototype */
typedef VOID (*LL_TRANSMIT_ROUTINE)(
    PVOID Context,
    PNDIS_PACKET NdisPacket,
    UINT Offset,
    PVOID LinkAddress,
    USHORT Type);

/* Frees the link layer context when the last reference to its interface goes; at <= DISPATCH_LEVEL */
typedef VOID (*LL_RELEASE_ROUTINE)(PVOID Context);

/* Most link layer multicast addresses an interface is asked to receive (LL_SET_MULTICAST_ROUTINE) */
#define LL_MULTICAST_MAX 8

/* Sets the multicast addresses the link layer receives besides its own address and broadcast: Count
   addresses of the interface's address length each, at Addresses (Count <= LL_MULTICAST_MAX). It only
   records them and applies them later at PASSIVE_LEVEL; callable at <= DISPATCH_LEVEL */
typedef VOID (*LL_SET_MULTICAST_ROUTINE)(PVOID Context, const UCHAR *Addresses, UINT Count);

/* Link layer to IP binding information */
typedef struct _LLIP_BIND_INFO {
    PVOID Context;                /* Pointer to link layer context information */
    UINT  HeaderSize;             /* Size of link level header */
    UINT  MinFrameSize;           /* Minimum frame size in bytes */
    PUCHAR Address;               /* Pointer to interface address */
    UINT  AddressLength;          /* Length of address in bytes */
    LL_TRANSMIT_ROUTINE Transmit; /* Transmit function for this interface */
    LL_RELEASE_ROUTINE Release;   /* Frees Context with the interface (NULL: nothing to free) */
    LL_SET_MULTICAST_ROUTINE SetMulticast; /* Multicast reception (NULL: none, as for the loopback) */
} LLIP_BIND_INFO, *PLLIP_BIND_INFO;

typedef struct _SEND_RECV_STATS {
    UINT InBytes;
    UINT InUnicast;
    UINT InNUnicast;
    UINT InDiscarded;
    UINT InErrors;
    UINT InDiscardedUnknownProto;
    UINT OutBytes;
    UINT OutUnicast;
    UINT OutNUnicast;
    UINT OutDiscarded;
    UINT OutErrors;
} SEND_RECV_STATS, *PSEND_RECV_STATS;

/* Additional IPv4 addresses of an interface (AddIPAddress on an interface that has an address): Unicast and Netmask
 * of the interface stay the primary address, these are the others. Context is what DeleteIPAddress takes: it is
 * at least IP_NTE_CONTEXT_BASE, so it is never the index of an interface (the primary address is deleted with that) */
#define IP_MAX_NTE 32
#define IP_NTE_CONTEXT_BASE 0x8000

typedef struct _IP_NTE {
    IPv4_RAW_ADDRESS Address;     /* Network byte order */
    IPv4_RAW_ADDRESS Netmask;
    USHORT Context;
} IP_NTE, *PIP_NTE;

/*
 * Information about an IP interface
 *
 * Lifetime: RefCount starts at 1, the reference of the link layer that created the interface
 * (LAN binding or loopback), which IPDestroyInterface drops. Each neighbor (NCE) on the interface
 * holds one, and so does every caller that got the interface from a lookup that references it
 * (FindOnLinkInterface, AddrLocateInterface, IPReferenceDefaultInterface, an interface entity of the
 * information requests). The memory, and the link layer context with it (Release), goes with the
 * last reference, so Context stays valid (NULL only for loopback) as long as the interface is.
 * Once Unbound is set (IPUnregisterInterface), no neighbor or route is added to the interface.
 */
typedef struct _IP_INTERFACE {
    LIST_ENTRY ListEntry;         /* Entry on list */
    OBJECT_FREE_ROUTINE Free;     /* Routine used to free resources used by the object */
    KSPIN_LOCK Lock;              /* Spin lock for this object */
    volatile LONG RefCount;       /* See above */
    volatile LONG Unbound;        /* Unregistered: no neighbor or route is added to it any more */
    LL_RELEASE_ROUTINE Release;   /* Frees Context with the interface */
    PVOID Context;                /* Pointer to link layer context information */
    UINT  HeaderSize;             /* Size of link level header */
    UINT  MinFrameSize;           /* Minimum frame size in bytes */
    UINT  MTU;                    /* Maximum transmission unit */
    UINT  Speed;                  /* Link speed */
    UINT  Metric;                 /* Interface metric */
    IP_ADDRESS Unicast;           /* Unicast address */
    IP_ADDRESS PointToPoint;      /* Point to point address */
    IP_ADDRESS Netmask;           /* Netmask */
    IP_ADDRESS Broadcast;         /* Broadcast */
    UNICODE_STRING Name;          /* Adapter name (GUID) */
    UNICODE_STRING Description;   /* Adapter description (Human readable) */
    PUCHAR Address;               /* Pointer to interface address */
    UINT  AddressLength;          /* Length of address in bytes */
    UINT  Index;                  /* Index of adapter (used to add ip addr) */
    LL_TRANSMIT_ROUTINE Transmit; /* Pointer to transmit function */
    LL_SET_MULTICAST_ROUTINE SetMulticast; /* Multicast reception, or NULL (LLIP_BIND_INFO) */
    PVOID TCPContext;             /* TCP Content for this interface */
    SEND_RECV_STATS Stats;        /* Send/Receive statistics */
    KSPIN_LOCK NteLock;           /* Protects Nte and NteCount; nothing is called while it is held */
    UINT NteCount;                /* Additional addresses in use */
    IP_NTE Nte[IP_MAX_NTE];       /* The additional addresses */
    UCHAR Ra6Flags;               /* IPv6: the M and O flags of the last router advertisement (TCP_IPV6_IF_RA_), ra6.c */
    UCHAR Ra6HopLimit;            /* IPv6: its current hop limit, 0 for none (ra6.c) */
    /* Per-interface parameters (ifcfg.c, SetIpInterfaceEntry); zero is the default of each */
    UINT  LinkMtu;                /* The MTU the adapter reported; MTU is what IPv4 uses (the link MTU or the lower one set) */
    UINT  Ip4MtuConfig;           /* IPv4 MTU set by hand, 0 = the link MTU */
    UINT  Ip6MtuConfig;           /* IPv6 MTU set by hand, 0 = the link MTU */
    UINT  Ip4MetricConfig;        /* IPv4 interface metric set by hand, 0 = automatic (Metric also takes a route's) */
    UINT  Ip6Metric;              /* IPv6 interface metric set by hand, 0 = automatic (Metric is the IPv4 one) */
    UCHAR Ip6RouterDiscovery;     /* 0 enabled (default), 1 disabled, 2 controlled by DHCP */
    UCHAR Ip6DadSet;              /* Ip6DadTransmits was set (otherwise 1) */
    UCHAR Ip6DadTransmits;        /* duplicate address detection probes per address */
    BOOLEAN McastListSet;         /* A multicast list was asked for with IPv6 off the adapters (if6.c, core lock) */
    /* IPv4 address conflict detection (RFC 5227), driven by IPAcdTick once a second */
    volatile LONG AcdSteps;       /* ACD_STEPS to go: the last one announces, the ones before probe; 0 idle */
    IPv4_RAW_ADDRESS AcdAddress;  /* The address being probed for: the sequence ends if Unicast is another one */
} IP_INTERFACE, *PIP_INTERFACE;

/* Address probes (from 0.0.0.0, a second apart) sent before an address is announced, as RFC 5227 and Windows do */
#define ACD_PROBES  3

/* The MTU IPv4 uses on an interface that knows its link MTU: the one set by hand when it is lower */
FORCEINLINE
UINT
IFEffectiveIp4Mtu(PIP_INTERFACE IF)
{
    return (IF->Ip4MtuConfig && IF->Ip4MtuConfig < IF->LinkMtu) ? IF->Ip4MtuConfig : IF->LinkMtu;
}

typedef struct _IP_SET_ADDRESS {
    ULONG NteIndex;
    IPv4_RAW_ADDRESS Address;
    IPv4_RAW_ADDRESS Netmask;
} IP_SET_ADDRESS, *PIP_SET_ADDRESS;

#define IP_PROTOCOL_TABLE_SIZE 0x100

typedef VOID (*IP_PROTOCOL_HANDLER)(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket);

/* Loopback adapter address information (network byte order) */
#define LOOPBACK_ADDRESS_IPv4   ((IPv4_RAW_ADDRESS)DH2N(0x7F000001))
#define LOOPBACK_BCASTADDR_IPv4 ((IPv4_RAW_ADDRESS)DH2N(0x7FFFFFFF))
#define LOOPBACK_ADDRMASK_IPv4  ((IPv4_RAW_ADDRESS)DH2N(0xFF000000))

/* An IPv4 address (network order) in 224.0.0.0/4 */
#define IPV4_IS_MULTICAST(A)    (((A) & DH2N(0xF0000000)) == DH2N(0xE0000000))

/* Protocol definitions */
#ifndef IPPROTO_RAW
#define IPPROTO_RAW     0   /* Raw IP */
#endif
#define IPPROTO_ICMP    1   /* Internet Control Message Protocol */
#define IPPROTO_IGMP    2   /* Internet Group Management Protocol */
#define IPPROTO_TCP     6   /* Transmission Control Protocol */
#define IPPROTO_UDP     17  /* User Datagram Protocol */

/* Timeout timer constants */
#define IP_TIMEOUT 1000 /* Timeout in milliseconds */
#define IP_DEFAULT_LINK_SPEED  10000

extern LIST_ENTRY InterfaceListHead;
extern KSPIN_LOCK InterfaceListLock;
extern LIST_ENTRY NetTableListHead;
extern KSPIN_LOCK NetTableListLock;

PIP_PACKET IPCreatePacket(
  ULONG Type);

PIP_PACKET IPInitializePacket(
    PIP_PACKET IPPacket,
    ULONG Type);

PIP_INTERFACE IPCreateInterface(
    PLLIP_BIND_INFO BindInfo);

VOID IPAddInterfaceRoute(
    PIP_INTERFACE IF);

VOID IPRemoveInterfaceRoute(
    PIP_INTERFACE IF);

VOID IPAcdStart(
    PIP_INTERFACE IF);

VOID IPAcdTick(VOID);

VOID IPAddNteRoute(
    PIP_INTERFACE IF,
    IPv4_RAW_ADDRESS Address,
    IPv4_RAW_ADDRESS Netmask,
    BOOLEAN Announce);

VOID IPRemoveNteRoute(
    PIP_INTERFACE IF,
    IPv4_RAW_ADDRESS Address,
    IPv4_RAW_ADDRESS Netmask);

VOID IPDestroyInterface(
    PIP_INTERFACE IF);

VOID IPReferenceInterface(
    PIP_INTERFACE IF);

VOID IPDereferenceInterface(
    PIP_INTERFACE IF);

BOOLEAN IPRegisterInterface(
    PIP_INTERFACE IF);

VOID IPUnregisterInterface(
    PIP_INTERFACE IF);

VOID NTAPI IPTimeoutDpcFn(PKDPC Dpc,
                          PVOID DeferredContext,
                          PVOID SystemArgument1,
                          PVOID SystemArgument2);

VOID IPDispatchProtocol(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket);

/* The IPv4, UDP and ICMP counters of IP_IPV4_STATS_ENTRY_ID (mibinfo.c). Every IPv4 datagram passes the receive
   and send routines of this driver, lwIP's TCP included, so they are counted here; ICMP by message type */
#define IP4_ICMP_TYPES 19

typedef struct _IP4_COUNTERS
{
    volatile LONG InReceives, InHdrErrors, InDiscards, InUnknownProtos, InDelivers;
    volatile LONG OutRequests, OutDiscards;
    volatile LONG ReasmReqds, ReasmOks, ReasmFails;
    volatile LONG FragOks, FragFails, FragCreates;
    volatile LONG UdpInDatagrams, UdpNoPorts, UdpInErrors, UdpOutDatagrams;
    volatile LONG IcmpInMsgs, IcmpInErrors, IcmpOutMsgs;
    volatile LONG IcmpIn[IP4_ICMP_TYPES], IcmpOut[IP4_ICMP_TYPES];
} IP4_COUNTERS;

extern IP4_COUNTERS Ip4Counters;

#define IP4_COUNT(Field) ((VOID)InterlockedIncrement(&Ip4Counters.Field))
#define IP4_COUNT_ADD(Field, Count) ((VOID)InterlockedExchangeAdd(&Ip4Counters.Field, (LONG)(Count)))
#define IP4_COUNT_ICMP(Direction, Type) \
    do { if ((Type) < IP4_ICMP_TYPES) InterlockedIncrement(&Ip4Counters.Icmp##Direction[(Type)]); } while (0)

VOID IPRegisterProtocol(
    UINT ProtocolNumber,
    IP_PROTOCOL_HANDLER Handler);

NTSTATUS IPStartup(PUNICODE_STRING RegistryPath);

NTSTATUS IPShutdown(VOID);

/* EOF */
