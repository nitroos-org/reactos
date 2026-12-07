/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private TDI extensions between AFD and tcpip.sys
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/*
 * A TDI_RECEIVE_DATAGRAM with this flag in its receive flags (a bit no documented TDI_RECEIVE_* flag uses; it fits
 * the USHORT the TDI helpers take) asks the transport to complete it with STATUS_PORT_UNREACHABLE, no data, when an
 * ICMP or ICMPv6 port unreachable comes back for a datagram the address object sent. AFD posts its datagram
 * receives with it while the socket reports port unreachable (SIO_UDP_CONNRESET on, the default), and the next
 * recv/recvfrom then fails with WSAECONNRESET, as on Windows. A client that does not set it never sees such a
 * completion.
 */
#define TDI_RECEIVE_NITRO_PORT_UNREACHABLE  0x00008000

/*
 * SO_OOBINLINE of a connected stream socket, set by AFD on the connection file object with IOCTL_TCP_SET_INFORMATION_EX
 * (INFO_CLASS_PROTOCOL, INFO_TYPE_CONNECTION, a ULONG: nonzero keeps the urgent byte of the peer in the stream, zero takes
 * it out of the stream into a slot that a TDI_RECEIVE_EXPEDITED receive reads).
 */
#define TCP_SOCKET_NITRO_OOBINLINE          0x4E540002

/*
 * A TDI_RECEIVE_EXPEDITED receive whose buffer holds one NITRO_OOB_ENTRY or more gets the urgent bytes the connection has
 * taken out of the stream, oldest first, as many as fit and are there: Information is the number of bytes of entries.
 * Pos is the number of bytes of the stream (urgent bytes not counted) that came before the urgent byte, so that a byte
 * can be put back into the stream where it was (SO_OOBINLINE switched on after it arrived). A buffer of less than one
 * entry gets the oldest urgent byte alone, as a single byte.
 */
typedef struct _NITRO_OOB_ENTRY
{
    ULONG Pos;
    UCHAR Byte;
    UCHAR Reserved[3];
} NITRO_OOB_ENTRY, *PNITRO_OOB_ENTRY;

/*
 * SO_OOBINLINE of a listening stream socket, set by AFD on its listen connection file object the same way: the
 * connections the listener takes from then on keep the urgent byte in the stream from their first segment, before
 * they are accepted (an urgent byte that arrives before accept() is then not taken out of the stream).
 */
#define TCP_SOCKET_NITRO_LISTEN_OOBINLINE   0x4E540003

/*
 * The source filter of one multicast group of a datagram socket (RFC 3678 semantics), set as a whole: the Winsock
 * helper (wshtcpip) keeps the socket API's rules (MCAST_*, IP_*_SOURCE*, IP/IPV6_ADD_MEMBERSHIP,
 * SIO_SET_MULTICAST_FILTER, SIOCSMSFILTER) and hands the stack the group's filter after every change, through
 * IOCTL_TCP_SET_INFORMATION_EX with this option id (INFO_TYPE_ADDRESS_OBJECT). INCLUDE with no source leaves the
 * group. InterfaceIndex 0 is the stack's choice (the socket's existing join of the group, else the default
 * multicast interface). Answers: STATUS_INVALID_PARAMETER (malformed; with NITRO_MCAST_FILTER_NEW, the socket has
 * the group already), STATUS_INVALID_ADDRESS (no such interface or group; not a member when leaving),
 * STATUS_INSUFFICIENT_RESOURCES (no room).
 */
#define NITRO_AO_OPTION_MCAST_FILTER    0x4E540001

#define NITRO_MCAST_INCLUDE             0
#define NITRO_MCAST_EXCLUDE             1

#define NITRO_MCAST_FAMILY_IP           4
#define NITRO_MCAST_FAMILY_IP6          6

#define NITRO_MCAST_FILTER_NEW          0x01

/* Sources one socket may list for one group (Windows takes at least 1100: release notes) */
#define NITRO_MCAST_MAX_SOURCES         1024

/* Groups one socket may join over IPv4: a fixed limit so that one socket cannot pin unbounded nonpaged pool (Windows
   took 70000 without an error). Over IPv6 the limit stays 20 (a process also holds at most 32 table entries there) */
#define NITRO_MCAST_MAX_GROUPS          1024
#define NITRO_MCAST_MAX_GROUPS6         20
#define NITRO_MCAST_MAX_GROUPS_OF(Family) ((Family) == NITRO_MCAST_FAMILY_IP6 ? NITRO_MCAST_MAX_GROUPS6 : NITRO_MCAST_MAX_GROUPS)

typedef struct _NITRO_MCAST_FILTER {
    unsigned long InterfaceIndex;
    unsigned char Family;           /* NITRO_MCAST_FAMILY_IP / _IP6 */
    unsigned char Mode;             /* NITRO_MCAST_INCLUDE / _EXCLUDE */
    unsigned char Flags;            /* NITRO_MCAST_FILTER_* */
    unsigned char Reserved;
    unsigned char Group[16];        /* an IPv4 group in the first 4 bytes (network order) */
    unsigned long NumSources;
    unsigned char Sources[1][16];   /* NumSources of them, IPv4 ones in the first 4 bytes */
} NITRO_MCAST_FILTER, *PNITRO_MCAST_FILTER;

#define NITRO_MCAST_FILTER_SIZE(n)  (FIELD_OFFSET(NITRO_MCAST_FILTER, Sources) + (n) * 16)
