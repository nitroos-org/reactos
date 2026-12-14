/*
   ------------------------------------
   ---------- Memory options ----------
   ------------------------------------
*/

/* This combo allows us to implement malloc, free, and realloc ourselves */
#define MEM_LIBC_MALLOC                 1
#define MEMP_MEM_MALLOC                 1

/* Define LWIP_COMPAT_MUTEX if the port has no mutexes and binary semaphores
 should be used instead */
#define LWIP_COMPAT_MUTEX               1
#define LWIP_COMPAT_MUTEX_ALLOWED       1

#define MEM_ALIGNMENT                   4

/* The core lock is ours (sys_arch.c): it tracks its owner and keeps
   the owner from being suspended while it holds the lock */
#define LOCK_TCPIP_CORE()               sys_lock_tcpip_core()
#define UNLOCK_TCPIP_CORE()             sys_unlock_tcpip_core()

/* Received packets enter lwIP on the receive worker of their adapter, under
   the core lock, instead of being posted to the tcpip thread. tcpip_input is
   only called from those workers, at PASSIVE_LEVEL with no lock held */
#define LWIP_TCPIP_CORE_LOCKING_INPUT   1

/* A SYN can reopen a connection in TIME-WAIT (ip/lwip_glue/tcp.c) */
#define LWIP_HOOK_FILENAME              "lwip_hooks.h"
#define LWIP_HOOK_IP4_INPUT(p, inp)     LibTCPReopenTimeWait(p, inp)
/* The same for IPv6, in tcp_input: the hook sees the verified segment, with the TIME-WAIT PCB of its 4-tuple (or none) */
#define LWIP_HOOK_TCP_SYN_REOPEN(pcb, tcphdr) LibTCPReopenTimeWait6(pcb, tcphdr)
/* The room a listener's owner stated takes effect before the next SYN is looked at */
#define LWIP_HOOK_TCP_LISTEN_SYN(lpcb)  LibTCPApplyListenRoom(lpcb)
/* The nonpaged pool of received data nobody has read is counted (ip/lwip_glue/tcp.c): the glue's receive queues,
   lwIP's out-of-order segments (charged when a segment is put on ooseq, released when it is freed) and refused_data
   (settled whenever it changes). Below a hard limit every segment inside the window is taken; past it a segment with
   new data inside the window is taken only if its connection's owner reads, waits or holds nothing (NITRO_TCP_RX_ADMIT,
   before the segment is acknowledged: one that is not taken is not acknowledged, and its sender sends it again) */
#define NITRO_TCP_RX_ADMIT(pcb, seqno, len, p)  LibTCPReceiveAdmit(pcb, seqno, len, p)
#define NITRO_TCP_RX_SEG_CHARGE(pcb, seg)       LibTCPReceiveSegCharge(pcb, seg)
#define NITRO_TCP_RX_SEG_RELEASE(seg)           LibTCPReceiveSegRelease(seg)
#define NITRO_TCP_RX_REFUSED(pcb)               LibTCPReceiveRefused(pcb)
#define LWIP_HOOK_TCP_ISN(local_ip, local_port, remote_ip, remote_port) \
    LibTCPNextIss(local_ip, local_port, remote_ip, remote_port)

#define LWIP_ARP                        0

#define ETH_PAD_SIZE                    2

#define IP_REASS_MAX_PBUFS              0xFFFFFFFF

#define IP_DEFAULT_TTL                  128

#define IP_SOF_BROADCAST                1

#define IP_SOF_BROADCAST_RECV           1

/* The IPv6 core (ip_addr_t is a tagged union). With Tcpip6\Parameters\DisabledComponents 0x10
 * (ip/transport/tcp/if6.c) no interface but the loopback one has an IPv6 address and no IPv6 frame reaches lwIP */
#define LWIP_IPV6                       1
/* MLD: the solicited-node groups of the addresses and the groups sockets joined (udp6.c), with the sockets' merged
 * source filters, are reported with MLDv2 (RFC 3810, MLD6_V2: state change reports, answers to general, group and
 * group-and-source specific queries), or MLDv1 (RFC 2710) while an MLDv1 querier is on the link, so switches and
 * routers that snoop MLD forward them to us.
 * Ethernet interfaces only (NETIF_FLAG_MLD6, if6.c). The adapter's multicast list stays ours (if6.c, no
 * mld_mac_filter). No cyclic 100 ms timer: one timeout while a report is pending, none on an idle machine (mld6.c).
 * The random report delay comes from udp6.c, so lwIP's LWIP_RAND users (port numbers) do not change. With MLD,
 * ip6_input takes the groups MLD has (udp6.c joins a socket's group there): LWIP_HOOK_IP6_MCAST_ACCEPT below is
 * used only with LWIP_IPV6_MLD 0 */
#define LWIP_IPV6_MLD                   1
#define MLD6_TMR_ON_DEMAND              1
#define MLD6_V2                         1
#define MLD6_RAND()                     LibMld6Random()
/* Router advertisement DNS servers (RFC 8106, up to 3 per advertisement) go to the stack's list for the resolver
 * (rdnss6.c); lwIP's own DNS client is not part of this tree */
#define LWIP_ND6_RDNSS_MAX_DNS_SERVERS  3
#define LWIP_HOOK_ND6_RDNSS(netif, addr, lifetime) LibTCPRdnss6Input(netif, addr, lifetime)
/* Router advertisement DNS search lists (RFC 8106 5.2) go to the stack's list too (ra6.c) */
#define LWIP_HOOK_ND6_DNSSL(netif, p, offset, length) LibTCPDnssl6Input(netif, p, offset, length)
/* The current hop limit and the M and O flags of router advertisements (ra6.c): the hop limit replaces the default of
 * datagrams whose sender chose none (ip6_output_if_src), the flags go to user mode with the interface */
#define LWIP_HOOK_ND6_RA_HEADER(netif, hop_limit, flags) LibNd6RaHeader(netif, hop_limit, flags)
#define LWIP_HOOK_IP6_HOP_LIMIT(netif, hl) LibIp6HopLimit(netif, hl)
/* Per-interface parameters (ifcfg.c, SetIpInterfaceEntry): an interface with router discovery disabled drops router
 * advertisements, and the number of DAD probes is the interface's (NitroOS hooks in nd6.c) */
#define LWIP_HOOK_ND6_RA_ACCEPT(netif) LibNd6RaAccept(netif)
#define LWIP_HOOK_ND6_DAD_ATTEMPTS(netif) LibNd6DadAttempts(netif)
/* Route information options (RFC 4191 2.3) become routes of the route table (route6.c): through the router that sent
 * the advertisement, with the metric of their preference, until their lifetime ends */
#define LWIP_HOOK_ND6_ROUTE_INFO(netif, router, prefix, length, preference, lifetime) \
    LibNd6RouteInfo(netif, router, prefix, length, preference, lifetime)
/* Stable random interface identifiers (RFC 7217, iid6.c): the SLAAC address of a prefix, and a new identifier
 * when DAD finds one in use (NitroOS hooks in nd6.c) */
#define LWIP_HOOK_ND6_SLAAC_ADDRESS(netif, prefix, addr) LibNd6SlaacAddress(netif, prefix, addr)
#define LWIP_HOOK_ND6_DAD_FAILED(netif, index) LibNd6DadFailed(netif, index)
/* The IPv6 counters (nd6info.c): every datagram that enters ip6_input */
#define LWIP_HOOK_IP6_INPUT(p, inp)     LibIp6CountInput(p, inp)
/* A router or on-link prefix that came or went is a route change for user mode (NotifyRouteChange2) */
#define LWIP_HOOK_ND6_ROUTES_CHANGED()  LibTCPRoutes6Changed()
/* The IPv6 route table (route6.c): the configured routes choose the interface and the next hop where they are the
 * best match; the ND timer ends their lifetimes (NitroOS hook in nd6.c) */
#define LWIP_HOOK_IP6_ROUTE(src, dest)  LibIp6Route(src, dest)
#define LWIP_HOOK_ND6_GET_GW(netif, dest) LibNd6GetGw(netif, dest)
/* ... and the temporary addresses (RFC 8981, temp6.c) are made, renewed and given their lifetimes there */
#define LWIP_HOOK_ND6_TMR()             (LibNd6Timer(), LibNd6TemporaryTimer())
/* Configured addresses (addr6.c) and temporary addresses (temp6.c): router advertisements and the DAD of the link-local
 * address leave them alone, and one marked skip-as-source is not chosen as a source (NitroOS hooks in nd6.c and ip6.c) */
#define LWIP_HOOK_ND6_ADDR_CONFIGURED(netif, i) (LibNd6AddrConfigured(netif, i) || LibNd6AddrTemporary(netif, i))
/* No free address slot for the stable address of a prefix: a temporary address of the interface gives way (temp6.c) */
#define LWIP_HOOK_ND6_NO_FREE_ADDRESS(netif) LibNd6MakeRoom(netif)
#define LWIP_HOOK_IP6_SKIP_SOURCE(netif, i) LibIp6SkipSource(netif, i)
/* Source address selection prefers a temporary address (RFC 6724 5 rule 7; NitroOS hook in ip6.c) */
#define LWIP_HOOK_IP6_SOURCE_TEMPORARY(netif, i) LibIp6SourceTemporary(netif, i)
/* Source address selection itself: RFC 6724 section 5 with the prefix policy table, the function user mode uses too
 * (policy6.c, sdk/lib/addrsel; NitroOS hook in ip6.c). The candidates still pass the two hooks above */
#define LWIP_HOOK_IP6_SELECT_SOURCE(netif, dest) LibIp6SelectSource(netif, dest)
/* Neighbour discovery tables (lwIP's defaults are 10 neighbours, 10 destinations, 5 prefixes, 3 routers). A host with
 * a few dozen peers on the link (a server, a lab network, several addresses per peer) cycled the 10 neighbour entries and
 * asked again for each one; the destination cache keeps the next hop and path MTU of each destination it talks to.
 * The tables are static data of tcpip.sys, about 7 KB all together (a neighbour entry about 56 bytes on 64 bit, a
 * destination 48, a prefix 32, a router 16), walked once a second by the neighbour discovery timer (nd6info.c and
 * route6.c answer from them; their answers stay far below the 64 KB cap). Routers: a home or office link has two or
 * three, a lab with several routers more. Prefixes: GUA, ULA and several advertised from one or more routers */
#define LWIP_ND6_NUM_NEIGHBORS          64
#define LWIP_ND6_NUM_DESTINATIONS       64
#define LWIP_ND6_NUM_PREFIXES           16
#define LWIP_ND6_NUM_ROUTERS            8
/* Address slots per interface: the link-local address, SLAAC addresses of the advertised prefixes, and configured
 * ones (lwIP's default is 3). Every SLAAC prefix takes two (the stable address and the temporary one, temp6.c), the
 * DHCPv6 client and AddIPAddress take more. A slot costs about 33 bytes per interface (address with zone, state, two
 * lifetimes); the loops over the slots are per datagram for the source and route choice (ip6.c), per interface.
 * Not more than 16: the answer of the IPv6 table (if6.c) is capped at 64 KB, 64 interfaces of 16 slots fill 49 KB, and
 * the slot masks of temp6.c are 16 bits wide */
#define LWIP_IPV6_NUM_ADDRESSES         16
/* Duplicate address detection probes per address: 1, as Windows 10 (Get-NetIPInterface DadTransmits of an Ethernet
 * interface on the oracle; lwIP's default is the same, stated here because the interfaces report it) */
#define LWIP_IPV6_DUP_DETECT_ATTEMPTS   1
/* Interface events: with IPv6 on, address changes set the adapter's multicast list (if6.c). Nothing listens
 * with it off */
#define LWIP_NETIF_EXT_STATUS_CALLBACK  1
/* Reassembly keeps its bookkeeping (a pointer and two offsets) in place of each fragment's 8-byte fragment
 * header; with 64-bit pointers it does not fit there, so it borrows room from the header before it instead
 * (ip6_frag.c asserts this once a second from ip6_reass_tmr otherwise) */
#define IPV6_FRAG_COPYHEADER            1
/* Fragments waiting for reassembly, over all IPv6 datagrams (IP_REASS_MAX_PBUFS stays the IPv4 one): a sender
 * that never completes its datagrams holds at most this many for IPV6_REASS_MAXAGE, and a 64K datagram in
 * 1280-byte fragments still fits */
#define IP6_REASS_MAX_PBUFS             128
/* A segment to an IPv6 listener is taken only if it came from this machine or passed the firewall (if6.c) */
#define LWIP_HOOK_TCP_INPACKET_PCB(pcb, hdr, optlen, opt1len, opt2, p) \
    (((pcb)->state == LISTEN && ip_current_is_v6()) ? LibTCPListenerInput6() : ERR_OK)
/* ICMPv6 error messages (destination unreachable, parameter problem...) are rate limited (if6.c) */
#define LWIP_HOOK_ICMP6_ERROR_ALLOWED() LibIcmp6ErrorAllowed()
/* NitroOS hooks in ip6_input (ip/transport/udp/udp6.c): UDP datagrams go to our datagram sockets (lwIP's UDP is
   off), and the multicast groups sockets joined are taken (only with LWIP_IPV6_MLD 0: MLD holds them otherwise) */
#define LWIP_HOOK_IP6_NEXTH_INPUT(p, inp, nexth) (LibIp6CountDelivered(p, inp, nexth), LibIp6NexthInput(p, inp, nexth))
#define LWIP_HOOK_IP6_MCAST_ACCEPT(inp, dest) LibIp6McastAccept(inp, dest)
#define LWIP_ICMP                       0

#define LWIP_RAW                        0

#define LWIP_UDP                        0

#define SO_REUSE                        1

#define SO_REUSE_RXTOALL                1

/* FIXME: These MSS and TCP Window definitions assume an MTU
 * of 1500. We need to add some code to lwIP which would allow us
 * to change these values based upon the interface we are
 * using. Currently ReactOS only supports Ethernet so we're
 * fine for now but it does need to be fixed later when we
 * add support for other transport mediums */
#define TCP_MSS                         1460
/* The loopback interface has an MTU of 16384: its connections use segments of 16344 bytes instead of
 * 11 segments of 1460 (each one a packet, a work item and an acknowledgement). An Ethernet connection
 * is still cut to its MTU (tcp_eff_send_mss_netif) */
#define TCP_MSS_LIMIT                   16344

/* The receive window is per connection (tcp_pcb.rcv_wnd_max). A connection starts with
 * TCP_WND_DEFAULT (what the SYN can announce); once AFD owns it, LibTCPSetReceiveWindow gives it the
 * window of its SO_RCVBUF, or LIBTCP_DEFAULT_WINDOW (2 MB) that autotunes up to TCP_WND (32 MB) if there
 * is none. Window scaling (shift 9: windows up to 32 MB, 512-byte steps) carries windows above 64K */
#define LWIP_WND_SCALE                  1

#define TCP_RCV_SCALE                   9

#define TCP_WND                         0x1FFFE00

#define TCP_WND_DEFAULT                 0x10000

/* The send buffer does not follow TCP_WND. It holds a whole AFD send window (64K, what SO_SNDBUF reads on
 * Windows) and a little more, so a window goes down in one TdiSend. At 0xFFFF a window left one byte over,
 * which stayed in flight until the next ACK and made the next non-blocking send fail as WSAEWOULDBLOCK.
 * (lwIP wants TCP_SNDLOWAT, half of it, below 0xFFFF - 4 * TCP_MSS) */
#define TCP_SND_BUF                     0x12000

#define TCP_MAXRTX                      8

/* NitroOS: give-up on data the peer does not acknowledge, as Windows Server 2022 does (measured 2026-11-21: a
   connection whose data was dropped is reset 19.0-19.1 s after the first lost send, the retransmissions doubling;
   the application sees WSAECONNRESET 10054 and Windows sends the reset). lwIP waited for TCP_MAXRTX retransmissions
   (1, 3, 6 ... 96 s apart: more than 6 minutes). The clock starts when the oldest unacknowledged data was sent and
   restarts with every acknowledgement that makes progress: a connection that only receives, or survives a link
   drop of a few seconds, is not affected; zero-window probing and keep-alive keep their own rules. The 500 ms timer
   of lwIP makes it 19.0-19.5 s. ERR_RST: the owner sees a reset (STATUS_CONNECTION_RESET) */
#define NITRO_TCP_DATA_GIVEUP_MS        19000

#define TCP_SYNMAXRTX                   4

/* NitroOS: connection setup times as Windows Server 2022 has them (measured 2026-11-20 on a dual-stack link whose
   IPv6 path is dead): the SYN is sent again after 1 s, each retransmission doubles the wait (SYNs at 0, 1, 3, 7 and
   15 s: the 4 retransmissions of TCP_SYNMAXRTX), and connect() fails 6 s after the last one, 21 s after the first,
   with WSAETIMEDOUT (lwIP: ERR_TIMEOUT); an application that tries the next address of the name does so then */
#define NITRO_TCP_SYN_RTO_MS            1000
#define NITRO_TCP_SYN_LAST_WAIT_MS      6000

/* Loss recovery. Segments that arrive after a hole are kept (TCP_QUEUE_OOSEQ, lwIP's default) and
 * acknowledged at once; SACK-permitted is offered in our SYN and accepted in the peer's, and the duplicate
 * acknowledgements carry SACK blocks (RFC 2018), as Windows does. Without them a sender that lost several
 * segments of one window (a burst: a congested queue, Wi-Fi, a host that hands a 64K offload burst to a lossy
 * link) learns of one hole per round trip: a 32 MB download over a 20 ms path with 0.1% burst loss took 85 s
 * instead of the 2.7 s of a Linux receiver. As the sender, the SACK blocks of the peer choose what is
 * retransmitted, and a partial acknowledgement retransmits the next hole at once (LWIP_TCP_SACK_IN, RFC 6582,
 * RFC 6675; our lwIP change) */
#define LWIP_TCP_SACK_OUT               1
#define LWIP_TCP_SACK_IN                1
/* With timestamps 3 blocks fit in an acknowledgement; the 4th entry keeps an older range for later */
#define LWIP_TCP_MAX_SACK_NUM           4
/* What one connection may hold out of order: no more bytes than its receive window, and no more segments
 * than a window of 512-byte segments (at least 64). A peer that sends only data beyond a hole, in segments of
 * one byte, otherwise makes every byte cost a segment of non-paged pool (about 200 bytes with the pbuf, the
 * frame and the queue entry). Segments over the limit are dropped from the far end and sent again by the peer */
#define TCP_OOSEQ_BYTES_LIMIT(pcb)      ((u32_t)TCP_WND_MAX(pcb))
#define TCP_OOSEQ_PBUFS_LIMIT(pcb)      ((u16_t)LWIP_MIN(32768U, LWIP_MAX(64U, (u32_t)TCP_WND_MAX(pcb) / 512U)))

/* NitroOS: a reset to the SYN does not end the attempt at once. Windows Server 2022 (measured 2026-11-21, IPv4 and
   IPv6, 8 connects to a closed port of a peer on the link) sends the SYN again about 0.5 s after each reset, 5 SYNs
   in all, and connect() fails with WSAECONNREFUSED after 2.01-2.03 s. Here: 4 more SYNs, each 500 ms after the
   reset before it (a timeout of lwIP's, not the 500 ms slow timer); the fifth reset ends the attempt with ERR_RST.
   This makes every refused connection take about 2 s, as on Windows, loopback included */
#define NITRO_TCP_SYN_RST_RETRIES       4
#define NITRO_TCP_SYN_RST_RETRY_MS      500

#define TCP_LISTEN_BACKLOG              1

/* thousands of connections sit in TIME-WAIT while a client loop runs: find them by hash, not by walking the list */
#define LWIP_TCP_TW_HASH                1

#define LWIP_TCP_TIMESTAMPS             1

#define LWIP_SOCKET                     0

#define LWIP_NETCONN                    0

/* Only the SNMP MIB-II counters are kept (MIB2_STATS): the IPv4 counters of GetIpStatistics, GetTcpStatistics,
 * GetUdpStatistics and GetIcmpStatistics (mibinfo.c). The other statistics of lwIP stay off */
#define LWIP_STATS                      1
#define MIB2_STATS                      1
#define LWIP_STATS_DISPLAY              0
#define LINK_STATS                      0
#define ETHARP_STATS                    0
#define IP_STATS                        0
#define IPFRAG_STATS                    0
#define ICMP_STATS                      0
#define IGMP_STATS                      0
#define UDP_STATS                       0
#define TCP_STATS                       0
#define MEM_STATS                       0
#define MEMP_STATS                      0
#define SYS_STATS                       0
#define IP6_STATS                       0
#define ICMP6_STATS                     0
#define IP6_FRAG_STATS                  0
#define MLD6_STATS                      0
#define ND6_STATS                       0

/*
   ---------------------------------------
   ---------- Debugging options ----------
   ---------------------------------------
*/

/**
 * TCP_DEBUG: Enable debugging for TCP.
 */
/* The debug checks walk every TCP control block on each segment and each removal (tcp_pcbs_sane);
 * with thousands of connections in TIME-WAIT they slowed the connect rate of a loop to a fifth */
#if DBG
#define TCP_DEBUG                       LWIP_DBG_ON
#else
#define TCP_DEBUG                       LWIP_DBG_OFF
#endif
