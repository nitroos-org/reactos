/*
 * PROJECT:     NitroOS TCP/IP driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IPv4 protocol counters for user mode (iphlpapi: GetIpStatistics, GetTcpStatistics, GetUdpStatistics,
 *              GetIcmpStatistics; netstat -s)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * IP_IPV4_STATS_ENTRY_ID hands out the SNMP MIB-II counters. The IPv4, UDP and ICMP ones are kept by this driver
 * (Ip4Counters, bumped by the receive and send routines of ip/network and by UDP and ICMP receive: lwIP only does
 * TCP here, its own IP, UDP and ICMP layers are not in use). The TCP ones are the MIB2_STATS counters of lwIP
 * (lwipopts.h), bumped under the core lock as plain increments; a 32-bit read of one needs no lock. They also count
 * the segments and the opens of IPv6 connections, which the IPv6 path counts apart (nd6info.c): those are taken off
 * here. The connection counts are the IPv4 connections of the moment (core lock).
 */

#include "precomp.h"

#include "lwip/stats.h"
#include "lwip/tcp.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/tcpip.h"

#if !LWIP_STATS || !MIB2_STATS
#error The IPv4 counters need MIB2_STATS (lwipopts.h)
#endif

IP4_COUNTERS Ip4Counters;

/* The part of a counter the IPv6 path has: never below zero (the two are read at different moments) */
static
ULONG
Mib4Minus(ULONG All, ULONG Ipv6)
{
    return All > Ipv6 ? All - Ipv6 : 0;
}

/* The IP_IPV4_STATS_ENTRY_ID answer: one TCP_IPV4_STATS. Returns its size; it is written when OutSize holds it */
ULONG
TCPQueryIpv4Stats(PVOID Out, ULONG OutSize)
{
    PTCP_IPV4_STATS Stats = Out;
    TCP_IPV6_STATS V6;
    const struct stats_mib2 *M = &lwip_stats.mib2;
    struct tcp_pcb *pcb;
    ULONG Established = 0, Connections = 0;

    if (Out == NULL || OutSize < sizeof(*Stats))
        return sizeof(*Stats);

    RtlZeroMemory(Stats, sizeof(*Stats));
    TCPQueryIpv6Stats(&V6, sizeof(V6));

    /* This computer does not forward datagrams, and a datagram that is not for it is not counted as an address error */
    Stats->IpInReceives = (ULONG)Ip4Counters.InReceives;
    Stats->IpInHdrErrors = (ULONG)Ip4Counters.InHdrErrors;
    Stats->IpInUnknownProtos = (ULONG)Ip4Counters.InUnknownProtos;
    Stats->IpInDiscards = (ULONG)Ip4Counters.InDiscards;
    Stats->IpInDelivers = (ULONG)Ip4Counters.InDelivers;
    Stats->IpOutRequests = (ULONG)Ip4Counters.OutRequests;
    Stats->IpOutDiscards = (ULONG)Ip4Counters.OutDiscards;
    Stats->IpReasmReqds = (ULONG)Ip4Counters.ReasmReqds;
    Stats->IpReasmOks = (ULONG)Ip4Counters.ReasmOks;
    Stats->IpReasmFails = (ULONG)Ip4Counters.ReasmFails;
    Stats->IpFragOks = (ULONG)Ip4Counters.FragOks;
    Stats->IpFragFails = (ULONG)Ip4Counters.FragFails;
    Stats->IpFragCreates = (ULONG)Ip4Counters.FragCreates;

    Stats->TcpActiveOpens = Mib4Minus(M->tcpactiveopens, V6.TcpActiveOpens);
    Stats->TcpPassiveOpens = Mib4Minus(M->tcppassiveopens, V6.TcpPassiveOpens);
    Stats->TcpAttemptFails = M->tcpattemptfails;
    Stats->TcpEstabResets = M->tcpestabresets;
    Stats->TcpInSegs = Mib4Minus(M->tcpinsegs, V6.TcpInSegs);
    Stats->TcpOutSegs = Mib4Minus(M->tcpoutsegs, V6.TcpOutSegs);
    Stats->TcpRetransSegs = M->tcpretranssegs;
    Stats->TcpInErrs = M->tcpinerrs;
    Stats->TcpOutRsts = M->tcpoutrsts;

    Stats->UdpInDatagrams = (ULONG)Ip4Counters.UdpInDatagrams;
    Stats->UdpNoPorts = (ULONG)Ip4Counters.UdpNoPorts;
    Stats->UdpInErrors = (ULONG)Ip4Counters.UdpInErrors;
    Stats->UdpOutDatagrams = (ULONG)Ip4Counters.UdpOutDatagrams;

    /* ICMP types: 0 echo reply, 3 destination unreachable, 4 source quench, 5 redirect, 8 echo, 11 time exceeded,
       12 parameter problem, 13 and 14 timestamp and its reply, 17 and 18 address mask and its reply */
    Stats->IcmpInMsgs = (ULONG)Ip4Counters.IcmpInMsgs;
    Stats->IcmpInErrors = (ULONG)Ip4Counters.IcmpInErrors;
    Stats->IcmpInDestUnreachs = (ULONG)Ip4Counters.IcmpIn[3];
    Stats->IcmpInTimeExcds = (ULONG)Ip4Counters.IcmpIn[11];
    Stats->IcmpInParmProbs = (ULONG)Ip4Counters.IcmpIn[12];
    Stats->IcmpInSrcQuenchs = (ULONG)Ip4Counters.IcmpIn[4];
    Stats->IcmpInRedirects = (ULONG)Ip4Counters.IcmpIn[5];
    Stats->IcmpInEchos = (ULONG)Ip4Counters.IcmpIn[8];
    Stats->IcmpInEchoReps = (ULONG)Ip4Counters.IcmpIn[0];
    Stats->IcmpInTimestamps = (ULONG)Ip4Counters.IcmpIn[13];
    Stats->IcmpInTimestampReps = (ULONG)Ip4Counters.IcmpIn[14];
    Stats->IcmpInAddrMasks = (ULONG)Ip4Counters.IcmpIn[17];
    Stats->IcmpInAddrMaskReps = (ULONG)Ip4Counters.IcmpIn[18];
    Stats->IcmpOutMsgs = (ULONG)Ip4Counters.IcmpOutMsgs;
    Stats->IcmpOutDestUnreachs = (ULONG)Ip4Counters.IcmpOut[3];
    Stats->IcmpOutTimeExcds = (ULONG)Ip4Counters.IcmpOut[11];
    Stats->IcmpOutEchos = (ULONG)Ip4Counters.IcmpOut[8];
    Stats->IcmpOutEchoReps = (ULONG)Ip4Counters.IcmpOut[0];

    /* The IPv4 connections of the moment: the open ones (ESTABLISHED and CLOSE-WAIT as MIB-II tcpCurrEstab has it)
       and every one that exists, listeners and TIME-WAIT included */
    LOCK_TCPIP_CORE();
    for (pcb = tcp_active_pcbs; pcb != NULL; pcb = pcb->next)
    {
        if (IP_IS_V6_VAL(pcb->local_ip))
            continue;
        Connections++;
        if (pcb->state == ESTABLISHED || pcb->state == CLOSE_WAIT)
            Established++;
    }
    for (pcb = tcp_tw_pcbs; pcb != NULL; pcb = pcb->next)
    {
        if (!IP_IS_V6_VAL(pcb->local_ip))
            Connections++;
    }
    {
        struct tcp_pcb_listen *lpcb;

        for (lpcb = tcp_listen_pcbs.listen_pcbs; lpcb != NULL; lpcb = lpcb->next)
        {
            if (!IP_IS_V6_VAL(lpcb->local_ip))
                Connections++;
        }
    }
    UNLOCK_TCPIP_CORE();

    Stats->TcpCurrEstab = Established;
    Stats->TcpNumConns = Connections;
    return sizeof(*Stats);
}
